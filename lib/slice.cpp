// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.
#include "config.h"
#include "slice.h"
#include "utils.h"

#include "llvm/ADT/SCCIterator.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constant.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalValue.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include <functional>
#include <map>
#include <optional>
#include <queue>
#include <set>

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

// Find all basic blocks on any CFG path from `current` back
// to `target` (walking predecessors), restricted to blocks
// dominated by `target`. Uses BFS instead of backtracking DFS
// to avoid exponential blowup on high-branching CFGs.
static bool walk(BasicBlock *current, BasicBlock *target,
                 set<BasicBlock*> &blocks,
                 DominatorTree &DT) {
  constexpr unsigned MaxBlocks = 20;
  set<BasicBlock*> visited = { current };
  queue<BasicBlock*> worklist;
  worklist.push(current);

  while (!worklist.empty()) {
    BasicBlock *bb = worklist.front();
    worklist.pop();

    if (bb == target)
      continue; // reached target, don't walk past it

    for (BasicBlock *pred : predecessors(bb)) {
      if (visited.count(pred))
        continue;
      // every block "dominates" an unreachable one, and no path from the
      // definition goes through it
      if (!DT.isReachableFromEntry(pred) || !DT.dominates(target, pred))
        continue;
      visited.insert(pred);
      if (visited.size() > MaxBlocks) {
        debug() << "[slicer] block too distant "
                << "from root, skipping\n";
        return false;
      }
      worklist.push(pred);
    }
  }

  if (!visited.count(target))
    return true; // no path found, but not an error

  blocks.insert(visited.begin(), visited.end());
  return true;
}

namespace minotaur {

//  * if a external value is outside the loop, and it does not dominates v,
//    do not extract it
optional<pair<reference_wrapper<Function>, Instruction*>>
Slice::extractExpr(Value &v) {
  debug() << "[slicer] slicing value " << v << ">>>\n";

  if (!isSupportedTy(v.getType())) {
    debug() << "[slicer] unsupported type " << *v.getType() << "\n";
    return nullopt;
  }

  assert(isa<Instruction>(&v) && "Expr to be extracted must be a Instruction");
  Instruction *vi = cast<Instruction>(&v);
  BasicBlock *vbb = vi->getParent();

  // Unreachable code need not be in SSA form (an instruction may use itself)
  // and optimizing it is pointless.
  if (!DT.isReachableFromEntry(vbb)) {
    debug() << "[slicer] value is in an unreachable block, skipping\n";
    return nullopt;
  }

  Loop *loopv = LI.getLoopFor(vbb);
  if (loopv) {
    debug() << "[slicer] value is in " << *loopv;

    if (!loopv->isLoopSimplifyForm()) {
      debug() << "[slicer] loop is not in simplified form, skipping\n";
      return nullopt;
    }
  }

  LLVMContext &ctx = f.getContext();
  set<Value*> visited;

  queue<tuple<Value*, unsigned>> worklist;

  ValueToValueMapTy vmap;
  set<Instruction*> insts;

  worklist.push({&v, 0});

  // pass 1;
  // + duplicate instructions, leave the operands untouched
  // + if there are intrinsic calls, create declares in the new module
  // * if the def of a use is not copied, the use will be treated as unknown,
  //   we will create an function argument for the def and replace the use
  //   with the argument.
  auto harvest = [&]() {
    while (!worklist.empty()) {
      // copy: the front element is destroyed by pop()
      auto [w, depth] = worklist.front();
      worklist.pop();

      if (depth >= config::slicer_max_depth)
        continue;

      if (!visited.insert(w).second)
        continue;

      if (Instruction *i = dyn_cast<Instruction>(w)) {
        BasicBlock *ibb = i->getParent();
        if (!DT.isReachableFromEntry(ibb))
          continue;

        Loop *loopi = LI.getLoopFor(ibb);

        // do not harvest instructions beyond loop boundry.
        if (loopi != loopv)
          continue;

        if (loopi && !loopi->isLoopSimplifyForm()) {
          debug() << "[slicer] loop is not in simplified form, skipping\n";
          continue;
        }

        auto ops = i->operands();

        // filter unknown operation by instruction
        if (CallInst *call = dyn_cast<CallInst>(i)) {
          auto callee = call->getCalledFunction();
          if (!callee) {
            debug() << "[slicer] unknown callee \n";
            continue;
          }
          if (!callee->isIntrinsic()) {
            debug() << "[slicer] non-intrinsic call: "
                    << callee->getName() << "\n";
            continue;
          }

          // bundle operands (e.g. a convergence token) are not arguments, so
          // the operand checks below would not see them
          if (call->hasOperandBundles()) {
            debug() << "[slicer] call with operand bundles\n";
            continue;
          }

          if (!m) {
            m = std::make_unique<Module>("", ctx);
            m->setDataLayout(f.getParent()->getDataLayout());
          }
          FunctionCallee intrindecl =
              m->getOrInsertFunction(
                  callee->getName(),
                  callee->getFunctionType(),
                  callee->getAttributes());

          vmap[callee] = intrindecl.getCallee();
          ops = call->args();
        } else if (auto phi = dyn_cast<PHINode>(i)) {
          bool phiHasUnknownIncome = false;
          if (ibb != vbb) {
            debug() << "[slicer] phi node is not in the same block as the value\n";
            phiHasUnknownIncome = true;
          } else {
            unsigned incomes = phi->getNumIncomingValues();
            for (unsigned i = 0; i < incomes; i++) {
              BasicBlock *block = phi->getIncomingBlock(i);
              Loop *loopphi = LI.getLoopFor(block);
              if (loopphi != loopv || !DT.isReachableFromEntry(block)) {
                phiHasUnknownIncome = true;
                break;
              }
              if (visited.count(phi->getIncomingValue(i))) {
                phiHasUnknownIncome = true;
                break;
              }
            }
          }
          // if a phi node has unknown income, do not harvest
          if (phiHasUnknownIncome) {
            debug() << "[slicer]" << *phi << " has external or constant income\n";
            continue;
          }
        }

        // filter unknown operation by operand type
        bool haveUnknownOperand = false;
        for (auto &op : ops) {
          if (isa<GlobalValue>(op)) {
            debug() << "[slicer] found instruction that uses GlobalValue\n";
            haveUnknownOperand = true;
            break;
          }
          if (isa<ConstantExpr>(op)) {
            debug() << "[slicer] found instruction that uses ConstantExpr\n";
            haveUnknownOperand = true;
            break;
          }
          // give up <i31 34, i31 ptrtoint (ptr @external_global to i31)>
          if (auto c = dyn_cast<Constant>(op)) {
            if (c->containsConstantExpression()) {
              haveUnknownOperand = true;
              break;
            }
          }
          auto op_ty = op->getType();
          if (!isSupportedTy(op_ty)) {
            debug() << "[slicer] found instruction with operands with type "
                    << *op_ty <<"\n";
            haveUnknownOperand = true;
            break;
          }
        }
        if (haveUnknownOperand) {
          continue;
        }

        insts.insert(i);

        for (auto &op : i->operands()) {
          if (!isa<Instruction>(op))
            continue;
          worklist.push({op, depth + 1});
        }
      } else {
        report_fatal_error("[slicer] Unknown value:" + w->getName() + "\n");
      }
    }
  };

  // The condition of a conditional branch that the slice copies, if it is an
  // instruction. The root block ends in the slice's return instead.
  auto copied_condition = [&](BasicBlock *bb) -> Instruction* {
    if (bb == vbb)
      return nullptr;
    auto *bi = dyn_cast<CondBrInst>(bb->getTerminator());
    return bi ? dyn_cast<Instruction>(bi->getCondition()) : nullptr;
  };

  // Collects the blocks of the slice: the root block, the blocks of the
  // harvested instructions and of the edges into harvested phis, and every
  // block on a path from a harvested definition to its use. Fails if a use
  // is too far away from its definition.
  set<BasicBlock*> blocks;
  auto collect_blocks = [&]() {
    blocks = { vbb };
    auto connect = [&](BasicBlock *use, Value *def) {
      auto *def_i = dyn_cast<Instruction>(def);
      if (!def_i || !insts.count(def_i) || def_i->getParent() == use)
        return true;
      debug() << "[slicer] walking from " << use->getName() << " to "
              << def_i->getParent()->getName() << "\n";
      return walk(use, def_i->getParent(), blocks, DT);
    };

    for (auto i : insts) {
      blocks.insert(i->getParent());
      if (auto *phi = dyn_cast<PHINode>(i)) {
        // a phi uses each value at the end of its incoming block
        for (unsigned j = 0; j < phi->getNumIncomingValues(); j++) {
          blocks.insert(phi->getIncomingBlock(j));
          if (!connect(phi->getIncomingBlock(j), phi->getIncomingValue(j)))
            return false;
        }
      } else {
        for (auto &op : i->operands())
          if (!connect(i->getParent(), op))
            return false;
      }
    }

    // a copied branch uses its condition; the paths added for one branch
    // can contain further branches
    for (bool grew = true; grew;) {
      grew = false;
      for (BasicBlock *bb : vector<BasicBlock*>(blocks.begin(), blocks.end())) {
        Instruction *cond = copied_condition(bb);
        if (!cond)
          continue;
        size_t before = blocks.size();
        if (!connect(bb, cond))
          return false;
        grew |= blocks.size() != before;
      }
    }
    return true;
  };

  // The slice is the operand tree of the root, plus the conditions of the
  // branches it copies: they decide which path reaches the root, so they
  // are treated like operands of the root. Harvesting a condition can bring
  // in more blocks, and with them more branches, so repeat until nothing is
  // added.
  set<Instruction*> conditions;
  for (;;) {
    harvest();

    // if no instructions satisfied the criteria of cloning, return null.
    if (insts.empty()) {
      debug() << "[slicer] no eligible instruction can be harvested, "
              << "skipping\n";
      return nullopt;
    }

    if (!collect_blocks())
      return nullopt;

    for (BasicBlock *bb : blocks)
      if (Instruction *cond = copied_condition(bb))
        if (conditions.insert(cond).second)
          worklist.push({cond, 1});

    if (worklist.empty())
      break;
  }

  // `insts` and `blocks` are ordered by address, which differs from run to
  // run. Everything that shapes the slice (clone order, argument numbering,
  // switch cases) walks these lists instead, which follow the function.
  vector<Instruction*> ordered_insts;
  vector<BasicBlock*> ordered_blocks;
  for (auto &bb : f) {
    if (blocks.count(&bb))
      ordered_blocks.push_back(&bb);
    for (auto &i : bb)
      if (insts.count(&i))
        ordered_insts.push_back(&i);
  }

  debug () << "[slicer] " << insts.size() << " instructions are harvested\n";
  for (auto &i : ordered_insts) {
    debug() << "[slicer] harvested instruction " << *i << "\n";
  }

  for (auto &bb : ordered_blocks) {
    debug () << "[slicer] harvested block " << bb->getName() << "\n";
  }


  // pass 2
  for (BasicBlock *orig_bb : ordered_blocks) {
    // the root block ends in the slice's return; its own terminator is not
    // copied, so it may be anything
    if (orig_bb == vbb)
      continue;
    Instruction *term = orig_bb->getTerminator();
    if (!isa<CondBrInst, UncondBrInst>(term)) {
      debug() << "[slicer] block " << orig_bb->getName()
              << " does not end in a branch, skipping\n";
      return nullopt;
    }

    // skip if condition of a branch is a ConstantExpr
    if (auto *bi = dyn_cast<CondBrInst>(term)) {
      if (isa<ConstantExpr>(bi->getCondition()))
        return nullopt;
    }
  }

  unsigned name_count = 0;
  // clone instructions
  vector<Instruction *> cloned_insts;
  for (auto inst : ordered_insts) {
    Instruction *c = inst->clone();
    // a debug location names the original function, and would make two
    // otherwise identical slices look different
    c->setDebugLoc(DebugLoc());
    vmap[inst] = c;
    mapping[c] = inst;
    cloned_insts.push_back(c);
  }

  // pass 3
  // + duplicate blocks
  BasicBlock *sinkbb = BasicBlock::Create(ctx, "sink");
  new UnreachableInst(ctx, sinkbb);

  set<BasicBlock *> cloned_blocks;
  map<BasicBlock *, BasicBlock *> bmap;
  {
    // pass 3.1.1;
    // + duplicate BB;
    for (BasicBlock *orig_bb : ordered_blocks) {
      BasicBlock *bb = BasicBlock::Create(ctx);
      bmap[orig_bb] = bb;
      vmap[orig_bb] = bb;
      cloned_blocks.insert(bb);
    }

    // pass 3.1.2:
    // + put in instructions
    for (Instruction *i : ordered_insts) {
      BasicBlock *dest_bb = bmap.at(i->getParent());
      cast<Instruction>(vmap[i])->insertInto(dest_bb, dest_bb->end());
      vmap[i]->setName("__n" + to_string(name_count++));
    }

    // pass 3.1.2:
    // + wire branch
    for (BasicBlock *orig_bb : ordered_blocks) {
      if (orig_bb == vbb)
        continue;
      Instruction *bi = orig_bb->getTerminator();
      Loop *loopbb = LI.getLoopFor(orig_bb);

      // harvesting blocks for phis may bring in loops, we untie those loops.
      BasicBlock *header = nullptr;
      if (loopbb) {
        header = loopbb->getHeader();
      }

      Instruction *cloned_bi = nullptr;
      if (auto *cond_bi = dyn_cast<CondBrInst>(bi)) {
        BasicBlock *truebb = nullptr, *falsebb = nullptr;
        if (bmap.count(bi->getSuccessor(0)) && bi->getSuccessor(0) != header)
          truebb = bmap.at(bi->getSuccessor(0));
        else
          truebb = sinkbb;
        if (bmap.count(bi->getSuccessor(1)) && bi->getSuccessor(1) != header)
          falsebb = bmap.at(bi->getSuccessor(1));
        else
          falsebb = sinkbb;
        cloned_bi = CondBrInst::Create(cond_bi->getCondition(), truebb,
                                      falsebb, bmap.at(orig_bb));
      } else {
        auto *uncond_bi = cast<UncondBrInst>(bi);
        BasicBlock *jumpbb = sinkbb;
        if (uncond_bi->getSuccessor(0) != header)
          jumpbb = bmap.at(uncond_bi->getSuccessor(0));
        cloned_bi = UncondBrInst::Create(jumpbb, bmap.at(orig_bb));
      }
      insts.insert(bi);
      cloned_insts.push_back(cloned_bi);
      //bb_insts[orig_bb].push_back(bi);
      vmap[bi] = cloned_bi;
    }

    // create ret
    ReturnInst *ret = ReturnInst::Create(ctx, vmap[&v]);
    BasicBlock *bb = bmap.at(vbb);
    ret->insertInto(bb, bb->end());
  }

  // pass 4;
  // + remap the operands of duplicated instructions
  // + if an operand value is unknown, reserve a function
  //   parameter for it
  set<Instruction*> cloned_set(cloned_insts.begin(),
                               cloned_insts.end());
  vector<Type *> argTys;
  map<Value *, unsigned> argMap;
  unsigned idx = 0;
  for (auto &i : cloned_insts) {
    RemapInstruction(i, vmap, RF_IgnoreMissingLocals);
    for (auto &op : i->operands()) {
      if (isa<Argument>(op) || isa<GlobalVariable>(op)) {
        if (argMap.count(op.get()))
          continue;
        argTys.push_back(op->getType());
        argMap[op.get()] = idx++;
      } else if (auto *op_i = dyn_cast<Instruction>(op)) {
        if (cloned_set.count(op_i))
          continue;
        if (argMap.count(op.get()))
          continue;
        argTys.push_back(op->getType());
        argMap[op.get()] = idx++;
      }
    }
  }
  argTys.push_back(Type::getInt16Ty(ctx));

  vector<BasicBlock *> block_without_preds;
  for (auto orig_bb : ordered_blocks) {
    BasicBlock *block = bmap.at(orig_bb);
    if (predecessors(block).empty())
      block_without_preds.push_back(block);
  }

  // create function
  if (!m) {
    m = std::make_unique<Module>("", ctx);
    m->setDataLayout(f.getParent()->getDataLayout());
  }
  Function *F = Function::Create(
      FunctionType::get(v.getType(), argTys, false),
      GlobalValue::ExternalLinkage, "cut", *m);

  for (auto &arg : F->args()) {
    string name;
    raw_string_ostream ss(name);
    ss << "__n" << name_count++;
    ss.flush();
    arg.setName(name);
  }

  // pass 5:
  // + replace the use of unknown value with the function parameter
  for (auto &i : cloned_insts) {
    for (auto &op : i->operands()) {
      if (argMap.count(op.get())) {
        Argument *Arg = F->getArg(argMap[op.get()]);
        mapping[Arg] = op;
        op.set(Arg);
      }
    }
  }

  // A slice that cannot be used is thrown away, and the caller moves on to
  // the next value: a malformed slice must never stop the compilation.
  auto discard = [&](const char *reason) {
    debug() << "[slicer] " << reason << ", skipping\n";
    for (BasicBlock *bb : cloned_blocks)
      if (!bb->getParent())
        bb->insertInto(F);
    if (!sinkbb->getParent())
      sinkbb->insertInto(F);
    F->eraseFromParent();
    return nullopt;
  };

  // every block is on a cycle that LoopInfo does not describe, e.g. an
  // irreducible one
  if (block_without_preds.empty())
    return discard("no entry block found");

  for (auto bb : block_without_preds) {
    for (auto &I : make_early_inc_range(*bb)) {
      if (PHINode *phi = dyn_cast<PHINode>(&I)) {
        phi->replaceAllUsesWith(PoisonValue::get(phi->getType()));
        phi->eraseFromParent();
      }
    }
  }

  BasicBlock *entry = nullptr;
  if (block_without_preds.size() > 1) {
    entry = BasicBlock::Create(ctx, "entry");
    SwitchInst *sw = SwitchInst::Create(F->getArg(idx), sinkbb, 1, entry);
    unsigned case_id = 23;
    for (BasicBlock *no_pred : block_without_preds) {
      sw->addCase(ConstantInt::get(IntegerType::get(ctx, 16), case_id++), no_pred);
    }
  }
  else {
    entry = block_without_preds.front();
  }

  entry->insertInto(F);

  for (auto orig_bb : ordered_blocks) {
    BasicBlock *nb = bmap.at(orig_bb);
    if (nb != entry)
      nb->insertInto(F);
  }

  sinkbb->insertInto(F);

  // make sure sliced function is loop free. LoopInfo only finds natural
  // loops, so look for any cycle in the CFG.
  for (auto scc = scc_begin(F); !scc.isAtEnd(); ++scc) {
    if (scc.hasCycle())
      return discard("a loop is generated");
  }

  eliminate_dead_code(*F);
  // validate the created function
  string err;
  raw_string_ostream err_stream(err);
  bool illformed = verifyFunction(*F, &err_stream);
  if (illformed) {
    debug() << err << "\n" << *F;
    return discard("illformed function generated");
  }

  debug()<< *F << "\n" << "<<< end of %" << v.getName() << " <<<\n";


  return pair<reference_wrapper<Function>, Instruction*>(*F,
    cast<Instruction>(vmap[&v]));
}

} // namespace minotaur
