// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.
#include "slice-check.h"
#include "slice.h"

#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SCCIterator.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"

#include <map>
#include <memory>
#include <optional>
#include <random>

using namespace llvm;
using namespace std;

namespace {

// A value is a constant, or null if it could not be computed.
using Known = Constant*;

class Machine {
  const DataLayout &DL;
  mt19937_64 &rng;
  // Whether instructions that are not functions of their operands produce
  // random values. Otherwise their value is not known.
  bool random_effects;

public:
  DenseMap<const Value*, Known> values;
  // values that do not exist; set to say that one of them was read
  SmallPtrSet<const Value*, 4> missing;
  mutable bool read_missing = false;
  // Values that the machine may get wrong: those that would be poison
  // under conditions it does not model (an overflow that a flag rules out),
  // and the random results of calls and loads, which keep no promise the
  // function makes about them. What the function knows about such a value
  // cannot be tested on a run.
  SmallPtrSet<const Value*, 16> may_be_poison;

  void noteIfMayBePoison(Instruction &i) {
    if (i.hasPoisonGeneratingAnnotations() || hasEffects(i) ||
        any_of(i.operands(), [&](Use &op) { return may_be_poison.count(op); }))
      may_be_poison.insert(&i);
  }

  // Whether `value` has the properties that the parameter `arg` claims.
  static bool hasClaimedProperties(const Argument &arg, Constant *value) {
    auto *vty = dyn_cast<FixedVectorType>(value->getType());
    for (unsigned idx = 0; idx < (vty ? vty->getNumElements() : 1); ++idx) {
      Constant *elem = vty ? value->getAggregateElement(idx) : value;
      auto range = arg.getRange();
      if (auto *n = dyn_cast_or_null<ConstantInt>(elem))
        if (range && !range->contains(n->getValue()))
          return false;
      if (auto *fp = dyn_cast_or_null<ConstantFP>(elem))
        if (fp->getValueAPF().classify() & arg.getNoFPClass())
          return false;
    }
    return true;
  }

  Machine(const DataLayout &DL, mt19937_64 &rng, bool random_effects)
    : DL(DL), rng(rng), random_effects(random_effects) {}

  Known get(Value *v) const {
    if (auto *c = dyn_cast<Constant>(v))
      return c;
    read_missing |= missing.count(v);
    auto it = values.find(v);
    return it == values.end() ? nullptr : it->second;
  }

  Known random(Type *ty) {
    if (auto *ity = dyn_cast<IntegerType>(ty)) {
      unsigned bits = ity->getBitWidth();
      switch (rng() % 5) {
      case 0:  return ConstantInt::get(ty, APInt::getZero(bits));
      case 1:  return ConstantInt::get(ty, APInt(bits, 1));
      case 2:  return ConstantInt::get(ty, APInt::getAllOnes(bits));
      case 3:  return ConstantInt::get(ty, APInt::getSignedMinValue(bits));
      default: break;
      }
      APInt r(bits, 0);
      for (unsigned i = 0; i < bits; i += 64)
        r.insertBits(APInt(64, rng()).trunc(min(64u, bits - i)), i);
      return ConstantInt::get(ty, r);
    }
    if (ty->isIEEELikeFPTy()) {
      auto *bits = cast<ConstantInt>(
        random(IntegerType::get(ty->getContext(),
                                ty->getPrimitiveSizeInBits())));
      return ConstantFP::get(ty, APFloat(ty->getFltSemantics(),
                                         bits->getValue()));
    }
    if (auto *vty = dyn_cast<FixedVectorType>(ty)) {
      // huge vectors only make the check slow
      if (vty->getNumElements() > 64)
        return nullptr;
      SmallVector<Constant*, 16> elems;
      for (unsigned i = 0; i < vty->getNumElements(); ++i) {
        Known elem = random(vty->getElementType());
        if (!elem)
          return nullptr;
        elems.push_back(elem);
      }
      return ConstantVector::get(elems);
    }
    return nullptr;
  }

  static bool hasEffects(Instruction &i) {
    if (auto *call = dyn_cast<CallBase>(&i)) {
      auto *callee = call->getCalledFunction();
      if (!callee || !callee->isIntrinsic())
        return true;
    }
    return isa<AllocaInst>(i) || i.mayReadOrWriteMemory() || i.mayThrow();
  }

  Known eval(Instruction &i, BasicBlock *prev) {
    if (auto *phi = dyn_cast<PHINode>(&i)) {
      int idx = prev ? phi->getBasicBlockIndex(prev) : -1;
      return idx < 0 ? nullptr : get(phi->getIncomingValue(idx));
    }
    if (hasEffects(i))
      return random_effects ? random(i.getType()) : nullptr;

    // folding a huge vector only makes the check slow
    auto *vty = dyn_cast<FixedVectorType>(i.getType());
    if (vty && vty->getNumElements() > 64)
      return nullptr;

    // Computing with an undefined value is a choice, and the folder may
    // choose differently for two ways of writing the same operation. Only
    // instructions that move values around pass it on unchanged.
    bool moves_values = isa<InsertElementInst>(i) ||
                        isa<ExtractElementInst>(i) ||
                        isa<ShuffleVectorInst>(i) || isa<BitCastInst>(i);
    SmallVector<Constant*, 8> ops;
    for (auto &op : i.operands()) {
      Known c = get(op);
      if (!c)
        return nullptr;
      if (!moves_values && !isa<Function>(c) &&
          (isa<UndefValue>(c) || c->containsUndefOrPoisonElement()))
        return nullptr;
      ops.push_back(c);
    }

    Constant *result;
    if (auto *cmp = dyn_cast<CmpInst>(&i))
      result = ConstantFoldCompareInstOperands(cmp->getPredicate(), ops[0],
                                               ops[1], DL);
    else
      result = ConstantFoldInstOperands(&i, ops, DL);
    if (!result || isa<ConstantExpr>(result))
      return nullptr;
    return picksItsNaN(i) ? withOneNaN(result) : result;
  }

  // An arithmetic operation may return any NaN when it returns one, and
  // which one it gets from the folder depends on things without meaning,
  // such as the order of the operands of an addition. Operations that only
  // move bits around have to keep the NaN they were given.
  static bool picksItsNaN(Instruction &i) {
    if (!i.getType()->isFPOrFPVectorTy())
      return false;
    if (auto *call = dyn_cast<IntrinsicInst>(&i)) {
      Intrinsic::ID id = call->getIntrinsicID();
      return id != Intrinsic::fabs && id != Intrinsic::copysign;
    }
    return i.isBinaryOp() || isa<FPTruncInst>(i) || isa<FPExtInst>(i) ||
           isa<SIToFPInst>(i) || isa<UIToFPInst>(i);
  }

  static Constant* withOneNaN(Constant *c) {
    if (auto *fp = dyn_cast<ConstantFP>(c))
      return fp->isNaN() ? ConstantFP::getQNaN(fp->getType()) : c;
    auto *vty = dyn_cast<FixedVectorType>(c->getType());
    if (!vty)
      return c;
    SmallVector<Constant*, 16> elems;
    for (unsigned idx = 0; idx < vty->getNumElements(); ++idx) {
      Constant *elem = c->getAggregateElement(idx);
      if (!elem)
        return c;
      elems.push_back(withOneNaN(elem));
    }
    return ConstantVector::get(elems);
  }

  // The block the terminator of `bb` goes to, if that is known.
  BasicBlock* next(BasicBlock *bb) const {
    Instruction *term = bb->getTerminator();
    if (auto *br = dyn_cast<UncondBrInst>(term))
      return br->getSuccessor(0);
    if (auto *br = dyn_cast<CondBrInst>(term)) {
      auto *cond = dyn_cast_or_null<ConstantInt>(get(br->getCondition()));
      return cond ? br->getSuccessor(cond->isZero() ? 1 : 0) : nullptr;
    }
    if (auto *sw = dyn_cast<SwitchInst>(term)) {
      auto *cond = dyn_cast_or_null<ConstantInt>(get(sw->getCondition()));
      return cond ? sw->findCaseValue(cond)->getCaseSuccessor() : nullptr;
    }
    return nullptr;
  }

  // Runs the phis of `bb`, which all read the values from before the block.
  void runPhis(BasicBlock *bb, BasicBlock *prev) {
    SmallVector<pair<PHINode*, Known>, 8> results;
    for (PHINode &phi : bb->phis())
      results.push_back({&phi, eval(phi, prev)});
    for (auto &[phi, value] : results)
      values[phi] = value;
  }
};

struct SliceOf {
  unique_ptr<minotaur::Slice> slicer;
  unique_ptr<Module> module;
  Function *cut = nullptr;
};

class Checker {
  Function &F;
  DominatorTree DT;
  const DataLayout &DL;
  mt19937_64 rng;
  raw_ostream &os;
  minotaur::ContractStats stats;
  map<Instruction*, SliceOf> slices;

  void violation(Instruction &root, const SliceOf &s, const Twine &what) {
    // one report per slice is enough
    if (stats.violations++ < 5) {
      os << "[contract] " << what << "\n  function: " << F.getName()
         << "\n  root:    " << root << "\n";
      if (s.cut)
        os << *s.cut;
    }
  }

  SliceOf& sliceOf(Instruction &root) {
    auto [it, fresh] = slices.try_emplace(&root);
    SliceOf &s = it->second;
    if (!fresh)
      return s;

    s.slicer = make_unique<minotaur::Slice>(F, DT);
    auto cut = s.slicer->extractExpr(root);
    if (!cut)
      return s;
    s.cut = &cut->first.get();
    s.module = s.slicer->getNewModule();
    ++stats.slices;
    checkShape(root, s, cut->second);
    return s;
  }

  // Everything a rewrite may read has to exist where the root is.
  void checkShape(Instruction &root, SliceOf &s, Instruction *cut_root) {
    auto &mapping = s.slicer->getValueMap();
    if (verifyFunction(*s.cut, nullptr))
      return violation(root, s, "the slice is not valid IR");

    for (Argument &arg : s.cut->args()) {
      if (arg.use_empty())
        return violation(root, s, "a parameter that nothing reads");
      Value *orig = mapping.lookup(&arg);
      if (!orig)
        return violation(root, s, "a parameter stands for no value");
      auto *orig_i = dyn_cast<Instruction>(orig);
      if (!orig_i && !isa<Argument>(orig))
        return violation(root, s, "a parameter stands for a constant");
      bool exists_at_root = !orig_i || DT.dominates(orig_i, &root);
      if (exists_at_root == minotaur::Slice::isGhostInput(arg))
        return violation(root, s, exists_at_root
          ? "an input that dominates the root is marked as a ghost"
          : "an input that does not dominate the root is not a ghost");
    }

    // a run of the slice starts at its entry and never repeats a block
    if (!s.cut->getEntryBlock().phis().empty())
      return violation(root, s, "a phi in the entry block of the slice");
    for (auto scc = scc_begin(s.cut); !scc.isAtEnd(); ++scc)
      if (scc.hasCycle())
        return violation(root, s, "the slice has a cycle");

    DominatorTree cut_dt(*s.cut);
    for (Instruction &i : instructions(*s.cut)) {
      if (&i != cut_root && !i.isTerminator() && i.use_empty())
        return violation(root, s, "an instruction that nothing reads");
      if (&i == cut_root || i.isTerminator() || !cut_dt.dominates(&i, cut_root))
        continue;
      auto *orig = dyn_cast_or_null<Instruction>(mapping.lookup(&i));
      if (!orig || !DT.dominates(orig, &root))
        return violation(root, s, "an instruction that dominates the root "
                                  "of the slice does not do so in the "
                                  "function");
    }
  }

  // Compares the slice of `root` with the value `root` just produced.
  void check(Instruction &root, const Machine &run) {
    SliceOf &s = sliceOf(root);
    if (!s.cut)
      return;

    Known expected = run.get(&root);
    Machine replay(DL, rng, false);
    bool known = expected != nullptr;
    for (Argument &arg : s.cut->args()) {
      Value *orig = s.slicer->getValueMap().lookup(&arg);
      if (!orig)
        return;
      // A ghost input may stand for a value on a path that was not taken;
      // then the slice must not read it.
      if (isa<Instruction>(orig) && !run.values.count(orig)) {
        if (!minotaur::Slice::isGhostInput(arg))
          return violation(root, s, "a real input of the slice has not been "
                                    "computed when the root runs");
        replay.missing.insert(&arg);
        continue;
      }
      Known value = run.get(orig);
      known &= value != nullptr;
      replay.values[&arg] = value;
      if (value && !run.may_be_poison.count(orig) &&
          !Machine::hasClaimedProperties(arg, value))
        return violation(root, s, "an input does not have a property that "
                                  "its parameter claims");
    }

    ++stats.checks;
    BasicBlock *bb = &s.cut->getEntryBlock();
    for (;;) {
      for (Instruction &i : *bb)
        if (!isa<PHINode>(i) && !i.isTerminator())
          replay.values[&i] = replay.eval(i, nullptr);

      Instruction *term = bb->getTerminator();
      BasicBlock *succ = replay.next(bb);
      if (replay.read_missing)
        return violation(root, s, "the slice reads a ghost input that has "
                                  "not been computed");
      if (auto *ret = dyn_cast<ReturnInst>(term)) {
        Known result = replay.get(ret->getReturnValue());
        if (!known || !result)
          ++stats.inconclusive;
        else if (result != expected)
          violation(root, s, "the slice returns a different value");
        return;
      }
      if (!succ) {
        if (known && isa<UnreachableInst>(term))
          violation(root, s, "the slice leaves the paths to the root");
        else
          ++stats.inconclusive;
        return;
      }
      replay.runPhis(succ, bb);
      bb = succ;
    }
  }

  void run() {
    Machine machine(DL, rng, true);
    for (Argument &arg : F.args()) {
      Known value = machine.random(arg.getType());
      if (!value && arg.getType()->isPointerTy())
        value = Constant::getNullValue(arg.getType());
      machine.values[&arg] = value;
      if (arg.hasAttribute(Attribute::Range) ||
          arg.hasAttribute(Attribute::NoFPClass))
        machine.may_be_poison.insert(&arg);
    }

    BasicBlock *bb = &F.getEntryBlock(), *prev = nullptr;
    for (unsigned steps = 0; bb && steps < 400; ++steps) {
      machine.runPhis(bb, prev);
      for (PHINode &phi : bb->phis()) {
        machine.noteIfMayBePoison(phi);
        check(phi, machine);
      }
      for (Instruction &i : *bb) {
        if (isa<PHINode>(i) || i.isTerminator() || i.getType()->isVoidTy())
          continue;
        machine.values[&i] = machine.eval(i, prev);
        machine.noteIfMayBePoison(i);
        check(i, machine);
      }
      prev = bb;
      bb = machine.next(bb);
    }
  }

public:
  Checker(Function &F, uint64_t seed, raw_ostream &os)
    : F(F), DT(F), DL(F.getParent()->getDataLayout()), rng(seed), os(os) {}

  minotaur::ContractStats check(unsigned runs) {
    // the shape of a slice is checked even if no run gets to its root
    for (Instruction &i : instructions(F))
      if (!i.getType()->isVoidTy() && DT.isReachableFromEntry(i.getParent()))
        sliceOf(i);
    for (unsigned r = 0; r < runs; ++r)
      run();
    return stats;
  }
};

} // namespace

namespace minotaur {

ContractStats checkSliceContract(Function &F, unsigned runs, uint64_t seed,
                                 raw_ostream &os) {
  if (F.isDeclaration())
    return {};
  return Checker(F, seed, os).check(runs);
}

} // namespace minotaur
