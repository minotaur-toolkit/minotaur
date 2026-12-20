// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.

// The slicer cuts the computation of one value, the root, out of a function.
//
// The contract. Replacing the root by a call to the slice must be a
// refinement of the function. A rewrite that refines the slice then refines
// the function, because refinement carries through the code around it.
//
// With control flow, the root depends on the path that was taken, so a slice
// copies blocks and branches and a run of it replays the end of the real
// execution. Three things make that replay faithful:
//
//  * The copied blocks form a region with one way in. The region starts at a
//    block that dominates the root and holds every block that the start
//    dominates and that can reach the root without passing the start again.
//    Every edge into a block of the region other than the start comes from
//    the region and is copied, so the replay is exactly the execution since
//    the last visit of the start block.
//
//  * The region is acyclic. Each of its blocks then runs at most once in the
//    replayed stretch, and every value has one meaning throughout it.
//
//  * A copied instruction is a fixed function of its operands. An instruction
//    that dominates the start block is copied without its block, as
//    straight-line code in front of the region (the prefix): its value was
//    settled before the region was entered.
//
// The root may also only run under conditions that are decided above the
// region: a branch that had to go one way for execution to get into it. A
// slice starts with these guards, and leaves through them for inputs with
// which the root would not have run.
//
// Values that the slice reads but does not copy become its parameters. A
// real input dominates the root; a rewrite may use it. A ghost input is
// fixed by the execution, but does not exist where the root is: a value of
// one arm of a diamond, or a branch condition computed there. The slice
// reads it, a rewrite must not. A rewrite has to refine the slice for every
// value of the ghost inputs, so it is right for the true ones.

#include "config.h"
#include "slice.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/Attributes.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constant.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalValue.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include <algorithm>
#include <optional>
#include <queue>
#include <string>
#include <vector>

using namespace llvm;
using namespace std;

using debug = minotaur::config::DebugStream<
    &minotaur::config::debug_slicer>;

// The slicer only handles integers, IEEE floating-point numbers and
// fixed-length vectors of those. Everything else (pointers, tokens,
// aggregates, scalable vectors, x86_fp80, ppc_fp128, ...) is left out, so an
// unfamiliar type is skipped instead of producing an invalid slice.
static bool isSupportedTy(llvm::Type *ty) {
  if (auto *vty = dyn_cast<VectorType>(ty)) {
    if (!isa<FixedVectorType>(vty))
      return false;
    ty = vty->getElementType();
  }
  return ty->isIntegerTy() || ty->isIEEELikeFPTy();
}

// A constant that only makes sense inside the original module.
static bool isBoundToModule(Value *v) {
  auto *c = dyn_cast<Constant>(v);
  return c && (isa<GlobalValue>(c) || isa<ConstantExpr>(c) ||
               c->containsConstantExpression());
}

// True if `i` can be copied: its value must be a fixed function of operands
// that a slice can hold.
static bool isCopyable(Instruction *i, DominatorTree &DT) {
  if (!DT.isReachableFromEntry(i->getParent()))
    return false;

  if (i->isTerminator() || !isSupportedTy(i->getType()))
    return false;

  if (i->mayReadOrWriteMemory() || i->mayThrow()) {
    debug() << "[slicer] not a function of its operands:" << *i << "\n";
    return false;
  }

  iterator_range<Use*> ops = i->operands();
  if (auto *call = dyn_cast<CallBase>(i)) {
    auto *callee = isa<CallInst>(call) ? call->getCalledFunction() : nullptr;
    if (!callee || !callee->isIntrinsic()) {
      debug() << "[slicer] not a call to an intrinsic:" << *i << "\n";
      return false;
    }
    // bundle operands (e.g. a convergence token) are not arguments
    if (call->hasOperandBundles()) {
      debug() << "[slicer] call with operand bundles\n";
      return false;
    }
    ops = call->args();
  }

  for (auto &op : ops) {
    if (isBoundToModule(op) || !isSupportedTy(op->getType())) {
      debug() << "[slicer] unsupported operand in" << *i << "\n";
      return false;
    }
  }
  return true;
}

// The name of a copied value, without its number: the instruction, or the
// intrinsic it calls ("add", "icmp", "smax", "x86_avx2_pavg_b"). It never
// ends in a digit, so the number that follows can be told apart, and never
// is one of the prefixes used for inputs and blocks.
static string nameAfter(Instruction *i) {
  string name = i->getOpcodeName();
  if (auto *call = dyn_cast<CallInst>(i)) {
    // "llvm.smax.i32" is the intrinsic "llvm.smax"
    StringRef base = Intrinsic::getBaseName(call->getIntrinsicID());
    base.consume_front("llvm.");
    name = base.str();
    replace(name.begin(), name.end(), '.', '_');
  }
  if (name == "in" || name == "ghost" || name == "bb" || name == "guard" ||
      name == "entry" || name == "sink")
    name += "_";
  if (isdigit(static_cast<unsigned char>(name.back())))
    name += "_";
  return name;
}

// The value a terminator branches on, if any.
static Value* getCondition(Instruction *term) {
  if (auto *br = dyn_cast<CondBrInst>(term))
    return br->getCondition();
  if (auto *sw = dyn_cast<SwitchInst>(term))
    return sw->getCondition();
  return nullptr;
}

// True if the terminator of `bb` can be copied with some of its successors
// redirected.
static bool hasCopyableTerminator(BasicBlock *bb) {
  Instruction *term = bb->getTerminator();
  if (!isa<CondBrInst, UncondBrInst, SwitchInst>(term))
    return false;
  Value *cond = getCondition(term);
  return !cond || !isBoundToModule(cond);
}

namespace {

struct Region {
  BasicBlock *start;
  SmallPtrSet<BasicBlock*, 16> blocks;
};

}

// The region that starts at `start`, which must dominate `root`: all blocks
// that `start` dominates and that reach `root` without passing `start`
// again. Fails if the region cannot be copied: it is too large, has a cycle,
// or one of its blocks ends in something other than a branch or a switch.
static optional<Region> regionFrom(BasicBlock *start, BasicBlock *root,
                                   DominatorTree &DT) {
  Region r = { start, {} };
  SmallVector<BasicBlock*, 16> worklist = { root };
  r.blocks.insert(root);

  // A reachable predecessor of a block that `start` strictly dominates is
  // dominated by `start` as well, so walking backwards stays in the region.
  while (!worklist.empty()) {
    BasicBlock *bb = worklist.pop_back_val();
    if (bb == start)
      continue;
    for (BasicBlock *pred : predecessors(bb)) {
      if (!DT.isReachableFromEntry(pred) || !r.blocks.insert(pred).second)
        continue;
      if (r.blocks.size() > minotaur::config::slicer_max_blocks) {
        debug() << "[slicer] region from " << start->getName()
                << " is too large\n";
        return nullopt;
      }
      worklist.push_back(pred);
    }
  }

  // The root block ends in the slice's return; its terminator is not copied.
  for (BasicBlock *bb : r.blocks) {
    if (bb != root && !hasCopyableTerminator(bb)) {
      debug() << "[slicer] block " << bb->getName()
              << " does not end in a branch or a switch\n";
      return nullopt;
    }
  }

  // The edges of the region are all edges between its blocks, except those
  // back into the start block. Sort the blocks topologically; a block that
  // is left over is on a cycle.
  auto inRegion = [&](BasicBlock *bb) {
    return bb != start && r.blocks.count(bb);
  };
  DenseMap<BasicBlock*, unsigned> pending;
  for (BasicBlock *bb : r.blocks)
    for (BasicBlock *succ : successors(bb))
      if (inRegion(succ))
        ++pending[succ];

  unsigned sorted = 0;
  worklist.push_back(start);
  while (!worklist.empty()) {
    BasicBlock *bb = worklist.pop_back_val();
    ++sorted;
    for (BasicBlock *succ : successors(bb))
      if (inRegion(succ) && --pending[succ] == 0)
        worklist.push_back(succ);
  }
  if (sorted != r.blocks.size()) {
    debug() << "[slicer] region from " << start->getName()
            << " has a cycle\n";
    return nullopt;
  }

  return r;
}

namespace minotaur {

optional<pair<reference_wrapper<Function>, Instruction*>>
Slice::extractExpr(Value &v) {
  debug() << "[slicer] slicing value " << v << ">>>\n";

  assert(isa<Instruction>(&v) && "Expr to be extracted must be a Instruction");
  Instruction *root = cast<Instruction>(&v);
  BasicBlock *rootbb = root->getParent();

  // Unreachable code need not be in SSA form (an instruction may use itself)
  // and optimizing it is pointless.
  if (!DT.isReachableFromEntry(rootbb)) {
    debug() << "[slicer] value is in an unreachable block, skipping\n";
    return nullopt;
  }

  // Step 1: decide what to copy.
  //
  // The region starts as the root block alone and grows upwards, to a
  // dominator of its start block, when an instruction asks for it.
  Region region = { rootbb, {} };
  region.blocks.insert(rootbb);
  SmallPtrSet<Instruction*, 32> copied;

  auto growTo = [&](BasicBlock *start) {
    if (start == region.start)
      return true;
    auto grown = regionFrom(start, rootbb, DT);
    if (!grown)
      return false;
    region = std::move(*grown);
    return true;
  };

  // Tries to add `i` to the slice. An instruction has to end up either in a
  // block of the region, where it is copied in place, or above the region,
  // where it joins the prefix.
  auto accept = [&](Instruction *i, bool may_grow) {
    if (!isCopyable(i, DT))
      return false;

    BasicBlock *bb = i->getParent();
    // the root block is only copied up to the root
    if (bb == rootbb && i != root && !i->comesBefore(root))
      return false;

    if (isa<PHINode>(i)) {
      // A phi picks its value by the edge that was taken, so its block has
      // to be inside the region, where all edges into it are copied.
      auto inside = [&]() {
        return bb != region.start && region.blocks.count(bb);
      };
      if (!inside()) {
        auto *idom = DT.getNode(bb)->getIDom();
        if (!may_grow || !idom)
          return false;
        BasicBlock *start =
          DT.findNearestCommonDominator(region.start, idom->getBlock());
        if (!growTo(start) || !inside()) {
          debug() << "[slicer] the edges into" << *i
                  << " cannot be copied\n";
          return false;
        }
      }
    } else if (!region.blocks.count(bb)) {
      // Not in the region, so it has to dominate it. Growing the region up
      // to its block keeps the branches in between, which say when the root
      // runs at all; if that is not possible it goes to the prefix.
      if (!DT.properlyDominates(bb, region.start))
        return false;
      if (may_grow)
        growTo(bb);
    }

    copied.insert(i);
    return true;
  };

  struct Candidate {
    Instruction *inst;
    unsigned depth;
    bool may_grow;
  };
  queue<Candidate> worklist;
  SmallPtrSet<Instruction*, 32> seen;

  auto harvest = [&]() {
    while (!worklist.empty()) {
      Candidate c = worklist.front();
      worklist.pop();

      if (c.depth >= config::slicer_max_depth || !seen.insert(c.inst).second)
        continue;
      if (!accept(c.inst, c.may_grow))
        continue;

      for (auto &op : c.inst->operands())
        if (auto *op_i = dyn_cast<Instruction>(op))
          worklist.push({op_i, c.depth + 1, c.may_grow});
    }
  };

  // the operand tree of the root
  worklist.push({root, 0, true});
  harvest();

  if (!copied.count(root)) {
    debug() << "[slicer] the root cannot be copied, skipping\n";
    return nullopt;
  }

  // Guards: the branches above the region that execution must have taken
  // one way to get into it. Walking up the dominator tree, a block guards
  // the one below it if every way into that block comes from the guard (or
  // from the block itself, around a loop) and the guard can also go
  // elsewhere. What the guard branched on still has the same value when the
  // root runs, because the guard is not passed again on the way.
  struct Guard {
    BasicBlock *block;
    BasicBlock *taken;
  };
  vector<Guard> guards;
  for (BasicBlock *below = region.start;
       guards.size() < config::slicer_max_guards;) {
    auto *idom = DT.getNode(below)->getIDom();
    if (!idom)
      break;
    BasicBlock *above = idom->getBlock();
    bool only_way_in = all_of(predecessors(below), [&](BasicBlock *pred) {
      return pred == above || !DT.isReachableFromEntry(pred) ||
             DT.dominates(below, pred);
    });
    bool can_go_elsewhere = any_of(successors(above), [&](BasicBlock *succ) {
      return succ != below;
    });
    if (only_way_in && can_go_elsewhere && hasCopyableTerminator(above))
      guards.push_back({above, below});
    below = above;
  }
  // outermost first, the order they are passed in
  reverse(guards.begin(), guards.end());

  // The branches of the region decide which path reaches the root, and the
  // guards say when the region is entered at all, so their conditions are
  // harvested like operands of the root. The region is final at this point:
  // a condition is not worth more blocks.
  vector<BasicBlock*> branching;
  for (Guard &guard : guards)
    branching.push_back(guard.block);
  for (auto &bb : f)
    if (&bb != rootbb && region.blocks.count(&bb))
      branching.push_back(&bb);
  for (BasicBlock *bb : branching) {
    Value *cond = getCondition(bb->getTerminator());
    if (auto *cond_i = dyn_cast_or_null<Instruction>(cond))
      worklist.push({cond_i, 1, false});
  }
  harvest();

  // A copy of a freeze makes a choice of its own. That is only invisible if
  // the original's choice is seen by nothing but copied instructions that
  // lead to the root, which the rewrite replaces. Otherwise the freeze stays
  // outside the slice. Dropping one can expose another, so repeat.
  auto seenOnlyThroughRoot = [&](Instruction *fr) {
    SmallVector<Instruction*, 8> stack = { fr };
    SmallPtrSet<Instruction*, 8> visited;
    while (!stack.empty()) {
      for (User *u : stack.pop_back_val()->users()) {
        auto *user = dyn_cast<Instruction>(u);
        if (!user || !copied.count(user))
          return false;
        if (user != root && visited.insert(user).second)
          stack.push_back(user);
      }
    }
    return true;
  };
  for (bool changed = true; changed;) {
    changed = false;
    SmallVector<Instruction*, 32> snapshot(copied.begin(), copied.end());
    for (Instruction *i : snapshot) {
      if (isa<FreezeInst>(i) && i != root && !seenOnlyThroughRoot(i)) {
        debug() << "[slicer] other code sees the choice of" << *i << "\n";
        copied.erase(i);
        changed = true;
      }
    }
  }

  // Keep only what the root, the branches and the guards read. An
  // instruction can lose its last reader when a freeze stays outside or when
  // an edge into a phi is not part of the region; a leftover would give the
  // slice a parameter that nothing uses.
  {
    SmallPtrSet<Instruction*, 32> needed;
    SmallVector<Instruction*, 32> stack;
    auto need = [&](Value *value) {
      auto *i = dyn_cast_or_null<Instruction>(value);
      if (i && copied.count(i) && needed.insert(i).second)
        stack.push_back(i);
    };
    need(root);
    for (BasicBlock *bb : branching)
      need(getCondition(bb->getTerminator()));
    while (!stack.empty()) {
      Instruction *i = stack.pop_back_val();
      auto *phi = dyn_cast<PHINode>(i);
      for (unsigned idx = 0; idx < i->getNumOperands(); ++idx)
        if (!phi || region.blocks.count(phi->getIncomingBlock(idx)))
          need(i->getOperand(idx));
    }
    copied = std::move(needed);
  }

  // Step 2: lay the slice out. Everything from here on follows the order of
  // the function, never the order of addresses, so the same code always
  // gives the same slice.
  vector<BasicBlock*> blocks = { region.start };
  vector<Instruction*> prefix;
  for (auto &bb : f) {
    bool in_region = region.blocks.count(&bb);
    if (in_region && &bb != region.start)
      blocks.push_back(&bb);
    if (in_region)
      continue;
    for (auto &i : bb)
      if (copied.count(&i))
        prefix.push_back(&i);
  }
  // the blocks of the prefix all dominate the start block, so they form a
  // chain; an instruction comes after the ones it uses
  stable_sort(prefix.begin(), prefix.end(),
              [&](Instruction *a, Instruction *b) {
    return DT.getNode(a->getParent())->getLevel() <
           DT.getNode(b->getParent())->getLevel();
  });

  debug() << "[slicer] region of " << blocks.size() << " block(s) from "
          << region.start->getName() << ", " << copied.size()
          << " instruction(s), " << prefix.size() << " in the prefix, "
          << guards.size() << " guard(s)\n";

  // Step 3: copy.
  LLVMContext &ctx = f.getContext();
  if (!m) {
    m = std::make_unique<Module>("", ctx);
    m->setDataLayout(f.getParent()->getDataLayout());
  }

  ValueToValueMapTy vmap;
  for (BasicBlock *bb : blocks)
    vmap[bb] = BasicBlock::Create(ctx);
  auto newBlock = [&](BasicBlock *bb) { return cast<BasicBlock>(vmap[bb]); };

  // Where execution leaves the paths to the root.
  BasicBlock *sink = nullptr;
  auto getSink = [&]() {
    if (!sink) {
      sink = BasicBlock::Create(ctx, "sink");
      new UnreachableInst(ctx, sink);
    }
    return sink;
  };

  vector<Instruction*> clones;
  auto copy = [&](Instruction *i, BasicBlock *into) {
    Instruction *c = i->clone();
    // a debug location names the original function, and would make two
    // otherwise identical slices look different
    c->setDebugLoc(DebugLoc());
    c->insertInto(into, into->end());
    clones.push_back(c);
    return c;
  };
  auto copyValue = [&](Instruction *i, BasicBlock *into) {
    Instruction *c = copy(i, into);
    vmap[i] = c;
    mapping[c] = i;

    if (auto *call = dyn_cast<CallInst>(i)) {
      Function *callee = call->getCalledFunction();
      vmap[callee] = m->getOrInsertFunction(callee->getName(),
                                            callee->getFunctionType(),
                                            callee->getAttributes())
                       .getCallee();
    }
    // only the edges of the region lead to a copied phi
    if (auto *phi = dyn_cast<PHINode>(c)) {
      for (unsigned idx = phi->getNumIncomingValues(); idx-- > 0;)
        if (!region.blocks.count(phi->getIncomingBlock(idx)))
          phi->removeIncomingValue(idx, false);
    }
  };

  // The guards are a chain of blocks in front of the region: each one takes
  // the branch of its guard, towards the region or out of the slice. The
  // prefix goes into the first block of the slice.
  vector<BasicBlock*> guard_blocks;
  for (size_t idx = 0; idx < guards.size(); ++idx)
    guard_blocks.push_back(BasicBlock::Create(ctx));
  BasicBlock *entry = guards.empty() ? newBlock(region.start)
                                     : guard_blocks[0];

  for (Instruction *i : prefix)
    copyValue(i, entry);

  for (size_t idx = 0; idx < guards.size(); ++idx) {
    BasicBlock *next = idx + 1 < guards.size() ? guard_blocks[idx + 1]
                                               : newBlock(region.start);
    Instruction *term = copy(guards[idx].block->getTerminator(),
                             guard_blocks[idx]);
    term->dropUnknownNonDebugMetadata();
    for (unsigned succ = 0; succ < term->getNumSuccessors(); ++succ)
      term->setSuccessor(succ, term->getSuccessor(succ) == guards[idx].taken
                                 ? next : getSink());
  }

  for (BasicBlock *bb : blocks) {
    BasicBlock *nb = newBlock(bb);
    for (auto &i : *bb) {
      if (copied.count(&i))
        copyValue(&i, nb);
      if (&i == root)
        break;
    }

    if (bb == rootbb) {
      ReturnInst::Create(ctx, vmap[root], nb);
      continue;
    }

    // An edge that leaves the region, or goes back to its start, is not on
    // the way to the root.
    Instruction *term = copy(bb->getTerminator(), nb);
    term->dropUnknownNonDebugMetadata();
    for (unsigned idx = 0; idx < term->getNumSuccessors(); ++idx) {
      BasicBlock *succ = term->getSuccessor(idx);
      if (succ == region.start || !region.blocks.count(succ))
        term->setSuccessor(idx, getSink());
    }
  }

  // Step 4: whatever a copy still reads from the function is a parameter.
  //
  // Parameters are numbered in the order they are first read. Where the
  // order of operands has no meaning it is made the same for all ways of
  // writing the code: `add a, b` and `add b, a`, or `a < b` and `b > a`,
  // give one slice.
  vector<Value*> inputs;
  DenseMap<Value*, unsigned> input_index;
  DenseMap<Value*, unsigned> position;
  for (unsigned idx = 0; idx < clones.size(); ++idx)
    position[clones[idx]] = idx;
  for (unsigned idx = 0; idx < blocks.size(); ++idx)
    position[newBlock(blocks[idx])] = idx;

  // copied values come first, in their order in the slice; then the
  // parameters known so far; then values that will become parameters, which
  // are numbered in whatever order they end up in; then constants
  auto rank = [&](Value *value) -> pair<unsigned, unsigned> {
    if (auto copy = position.find(value); copy != position.end())
      return { 0, copy->second };
    if (auto input = input_index.find(value); input != input_index.end())
      return { 1, input->second };
    return { isa<Constant>(value) ? 3u : 2u, 0 };
  };
  auto putInOrder = [&](Instruction *c) {
    if (auto *phi = dyn_cast<PHINode>(c)) {
      // the edges of a phi, in the order of the blocks they come from
      vector<pair<BasicBlock*, Value*>> edges;
      for (unsigned idx = 0; idx < phi->getNumIncomingValues(); ++idx)
        edges.push_back({phi->getIncomingBlock(idx),
                         phi->getIncomingValue(idx)});
      stable_sort(edges.begin(), edges.end(), [&](auto &a, auto &b) {
        return position[a.first] < position[b.first];
      });
      for (unsigned idx = 0; idx < edges.size(); ++idx) {
        phi->setIncomingBlock(idx, edges[idx].first);
        phi->setIncomingValue(idx, edges[idx].second);
      }
      return;
    }

    auto *cmp = dyn_cast<CmpInst>(c);
    if (!cmp && !c->isCommutative())
      return;
    auto first = rank(c->getOperand(0)), second = rank(c->getOperand(1));
    if (cmp) {
      // with nothing to tell the operands apart, write it as "less than"
      if (second < first ||
          (first == second && cmp->getSwappedPredicate() > cmp->getPredicate()))
        cmp->swapOperands();
    } else if (second < first) {
      Value *op = c->getOperand(0);
      c->setOperand(0, c->getOperand(1));
      c->setOperand(1, op);
    }
  };

  for (Instruction *c : clones) {
    RemapInstruction(c, vmap, RF_IgnoreMissingLocals);
    putInOrder(c);
    for (auto &op : c->operands()) {
      if (!isa<Argument>(op) && (!isa<Instruction>(op) || position.count(op)))
        continue;
      if (input_index.try_emplace(op.get(), inputs.size()).second)
        inputs.push_back(op.get());
    }
  }

  vector<Type*> input_types;
  for (Value *input : inputs)
    input_types.push_back(input->getType());

  Function *F = Function::Create(
      FunctionType::get(root->getType(), input_types, false),
      GlobalValue::ExternalLinkage, "cut", *m);

  // the attribute that changes what an instruction computes
  if (f.hasFnAttribute(Attribute::DenormalFPEnv))
    F->addFnAttr(f.getFnAttribute(Attribute::DenormalFPEnv));

  for (BasicBlock *guard : guard_blocks)
    guard->insertInto(F);
  for (BasicBlock *bb : blocks)
    newBlock(bb)->insertInto(F);
  if (sink)
    sink->insertInto(F);

  // Names say what a value is and never depend on the original function, so
  // equal code gives equal slices. A copied value is named after what
  // computes it, followed by its position among the copied values; that
  // number alone makes it unique. Inputs, ghost inputs and blocks are
  // numbered on their own under prefixes that no instruction has.
  bool renamed = false;
  auto setName = [&](Value *value, const string &name) {
    value->setName(name);
    // LLVM changes a name that is already taken
    renamed |= value->getName() != name;
  };

  unsigned value_count = 0;
  for (Instruction *c : clones)
    if (!c->getType()->isVoidTy())
      setName(c, nameAfter(c) + to_string(value_count++));

  unsigned input_count = 0, ghost_count = 0;
  for (unsigned idx = 0; idx < inputs.size(); ++idx) {
    Argument *arg = F->getArg(idx);
    mapping[arg] = inputs[idx];

    // an input that does not dominate the root does not exist there
    auto *input_i = dyn_cast<Instruction>(inputs[idx]);
    if (input_i && !DT.dominates(input_i, root)) {
      arg->addAttr(Attribute::get(ctx, GhostAttribute));
      setName(arg, "ghost" + to_string(ghost_count++));
    } else {
      setName(arg, "in" + to_string(input_count++));
    }
  }

  setName(entry, "entry");
  for (unsigned idx = 1; idx < guard_blocks.size(); ++idx)
    setName(guard_blocks[idx], "guard" + to_string(idx));
  for (unsigned idx = guards.empty() ? 1 : 0; idx < blocks.size(); ++idx)
    setName(newBlock(blocks[idx]), "bb" + to_string(idx));

  for (Instruction *c : clones) {
    for (auto &op : c->operands()) {
      auto input = input_index.find(op.get());
      if (input != input_index.end())
        op.set(F->getArg(input->second));
    }
  }

  // The construction keeps every definition above its uses, and gives every
  // value a name of its own. Check both anyway: a malformed slice must never
  // stop the compilation, and a changed name would make the slice depend on
  // more than its code.
  string err;
  raw_string_ostream err_stream(err);
  if (renamed)
    err_stream << "two values of the slice were given the same name";
  if (renamed || verifyFunction(*F, &err_stream)) {
    debug() << err << "\n" << *F
            << "[slicer] illformed function generated, skipping\n";
    F->eraseFromParent();
    return nullopt;
  }

  debug() << *F << "\n" << "<<< end of %" << v.getName() << " <<<\n";

  return pair<reference_wrapper<Function>, Instruction*>(*F,
    cast<Instruction>(vmap[root]));
}

} // namespace minotaur
