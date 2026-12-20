// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.

// The slicer cuts the computation of one value, the root, out of a function.
//
// The contract. Replacing the root by a call to the slice must be a
// refinement of the function. A rewrite that refines the slice then refines
// the function, because refinement carries through the code around it.
//
// The chain. The blocks that dominate the root's block form a chain, from
// the entry of the function down to the root. Execution passes them in that
// order on its way to the root, and what happens between two neighbours is
// one link of the chain: the blocks that lie on a way from the upper block
// to the lower one. A slice either copies a link, with all its blocks and
// branches, or skips it.
//
//  * A copied link is replayed. Every way into one of its blocks comes
//    from the link itself, and the link has no cycle, so a run of the copy
//    follows the real execution from its last visit of the upper block to
//    its arrival at the lower one, and each block runs at most once. A phi
//    can be copied because the edge into it is taken again. Where a branch
//    of the link leads out of it, the copy stops: with such inputs the root
//    would not have run.
//
//  * A skipped link leaves no trace. The instructions of the chain itself
//    need no branches to be copied: an instruction in a block of the chain
//    has settled its value by the time the next block of the chain is
//    reached, so it is copied as straight-line code.
//
// A link is copied when a value needs it (a phi at its lower block, or an
// instruction inside it), or as a guard: because it can be left, so that
// arriving at its lower block says something about the inputs.
//
// The parameters. A value that the slice reads but does not copy becomes a
// parameter. A real input dominates the root; a rewrite may use it. A ghost
// input is fixed by the execution but does not exist where the root is: a
// value computed inside a link, on one of several ways through it. The
// slice reads it, a rewrite must not. A rewrite has to refine the slice for
// every value of the ghost inputs, so it is right for the true ones.
//
// What is copied. Only instructions that are a fixed function of their
// operands. A freeze is one only if nothing outside the slice sees what it
// picked.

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
#include <map>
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
  if (name == "in" || name == "ghost" || name == "bb" || name == "entry" ||
      name == "sink")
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

// One link of the dominator chain: the blocks on the ways from `upper` to
// `lower`, both included. `upper` is the immediate dominator of `lower`.
struct Link {
  BasicBlock *upper;
  BasicBlock *lower;
  SmallPtrSet<BasicBlock*, 8> blocks;
  // The blocks in an order that follows the edges, from `upper` to `lower`.
  // It only depends on the shape of the link, not on where the function
  // happens to keep its blocks.
  vector<BasicBlock*> order;
  // Whether a branch of the link leads out of it. Only then does arriving
  // at `lower` say anything about the values the branches tested.
  bool can_be_left = false;

  // The blocks whose terminator belongs to the link: all but `lower`.
  bool branchesIn(BasicBlock *bb) const {
    return bb != lower && blocks.count(bb);
  }
  // The blocks a branch of the link can go to: all but `upper`. Going back
  // to `upper` starts the link over, which a replay never does.
  bool leadsTo(BasicBlock *bb) const {
    return bb != upper && blocks.count(bb);
  }
};

// The link above `lower`, if it can be copied: it must not be larger than
// `max_blocks`, must have no way in except at its ends and no cycle, and
// its blocks must end in a branch or a switch.
optional<Link> findLinkAbove(BasicBlock *lower, DominatorTree &DT,
                             unsigned max_blocks) {
  Link link;
  link.lower = lower;
  link.upper = DT.getNode(lower)->getIDom()->getBlock();
  link.blocks.insert(lower);

  // Walk back from `lower`. A block that `lower` dominates comes after it
  // and is not on a way to it; the edge from such a block is the back edge
  // of a loop that `lower` heads. For a block inside the link there is no
  // such excuse: it would be entered from behind the link.
  SmallVector<BasicBlock*, 8> worklist = { lower };
  while (!worklist.empty()) {
    BasicBlock *bb = worklist.pop_back_val();
    if (bb == link.upper)
      continue;
    for (BasicBlock *pred : predecessors(bb)) {
      if (!DT.isReachableFromEntry(pred))
        continue;
      if (DT.dominates(lower, pred)) {
        if (bb == lower)
          continue;
        debug() << "[slicer] the link above " << lower->getName()
                << " is entered from below\n";
        return nullopt;
      }
      if (!link.blocks.insert(pred).second)
        continue;
      if (link.blocks.size() > max_blocks) {
        debug() << "[slicer] the link above " << lower->getName()
                << " is too large\n";
        return nullopt;
      }
      worklist.push_back(pred);
    }
  }

  DenseMap<BasicBlock*, unsigned> pending;
  for (BasicBlock *bb : link.blocks) {
    if (bb == lower)
      continue;
    if (!hasCopyableTerminator(bb)) {
      debug() << "[slicer] block " << bb->getName()
              << " does not end in a branch or a switch\n";
      return nullopt;
    }
    for (BasicBlock *succ : successors(bb)) {
      if (link.leadsTo(succ))
        ++pending[succ];
      else
        link.can_be_left = true;
    }
  }

  // Sort the blocks along the edges of the link: a block is next once all
  // edges into it have been followed. One that is left over is on a cycle.
  link.order.push_back(link.upper);
  for (unsigned next = 0; next < link.order.size(); ++next) {
    BasicBlock *bb = link.order[next];
    if (bb == lower)
      continue;
    for (BasicBlock *succ : successors(bb))
      if (link.leadsTo(succ) && --pending[succ] == 0)
        link.order.push_back(succ);
  }
  if (link.order.size() != link.blocks.size()) {
    debug() << "[slicer] the link above " << lower->getName()
            << " has a cycle\n";
    return nullopt;
  }
  return link;
}

// Decides what a slice of `root` copies: which instructions, and which
// links of the dominator chain.
class Selection {
  DominatorTree &DT;

  // Links by the level of their lower block in the chain. A link that
  // was looked at and cannot be copied is remembered as such.
  map<unsigned, optional<Link>> links;
  SmallPtrSet<BasicBlock*, 16> blocks;

  struct Candidate {
    Instruction *inst;
    unsigned depth;
    // whether a link may be copied for its sake
    bool worth_a_link;
  };
  queue<Candidate> worklist;
  SmallPtrSet<Instruction*, 32> seen;

  // The link at level k, if it can be copied and the slice has room for
  // its blocks. `wanted` says whether the link is worth having.
  template <typename Wanted>
  const Link* copyLink(unsigned k, Wanted wanted) {
    optional<Link> fresh;
    if (k + 1 < chain.size())
      fresh = findLinkAbove(chain[k], DT, minotaur::config::slicer_max_blocks);
    if (fresh) {
      unsigned added = count_if(fresh->blocks.begin(), fresh->blocks.end(),
                                [&](BasicBlock *bb) {
        return !blocks.count(bb);
      });
      if (blocks.size() + added > minotaur::config::slicer_max_blocks ||
          !wanted(*fresh))
        fresh.reset();
    }
    if (fresh)
      blocks.insert(fresh->blocks.begin(), fresh->blocks.end());
    auto &slot = links[k] = std::move(fresh);
    return slot ? &*slot : nullptr;
  }

  // The link at level k. If it has not been looked at yet, it is copied
  // when `copy_it` says so.
  const Link* link(unsigned k, bool copy_it) {
    auto known = links.find(k);
    if (known != links.end())
      return known->second ? &*known->second : nullptr;
    return copy_it ? copyLink(k, [](const Link &) { return true; }) : nullptr;
  }

  // The link that `bb` is inside of, if `bb` is not on the chain itself.
  const Link* linkAround(BasicBlock *bb, bool copy_it) {
    auto k = linkIndexOf(bb);
    const Link *around = k ? link(*k, copy_it) : nullptr;
    return around && around->blocks.count(bb) ? around : nullptr;
  }

  // Tries to add `i` to the slice.
  bool accept(Instruction *i, bool worth_a_link) {
    if (!isCopyable(i, DT))
      return false;

    BasicBlock *bb = i->getParent();
    auto on_chain = level.find(bb);
    if (on_chain == level.end())
      // inside a link, which then has to be copied
      return linkAround(bb, worth_a_link) != nullptr;

    // the root's block is only copied up to the root
    if (bb == chain[0] && i != root && !i->comesBefore(root))
      return false;
    if (!isa<PHINode>(i))
      return true;

    // A phi picks its value by the edge that was taken. The link above its
    // block replays every edge that comes from above; a back edge of a loop
    // the block heads is not among them.
    const Link *above = link(on_chain->second, worth_a_link);
    bool every_edge = above &&
      all_of(predecessors(bb), [&](BasicBlock *pred) {
        return !DT.isReachableFromEntry(pred) || above->branchesIn(pred);
      });
    if (!every_edge)
      debug() << "[slicer] the edges into" << *i << " cannot be copied\n";
    return every_edge;
  }

  void harvest() {
    while (!worklist.empty()) {
      Candidate c = worklist.front();
      worklist.pop();

      if (c.depth >= minotaur::config::slicer_max_depth ||
          !seen.insert(c.inst).second)
        continue;
      if (!accept(c.inst, c.worth_a_link))
        continue;
      copied.insert(c.inst);

      for (auto &op : c.inst->operands())
        if (auto *op_i = dyn_cast<Instruction>(op))
          worklist.push({op_i, c.depth + 1, c.worth_a_link});
    }
  }

  // Looks for guards: links that no value needs, but that can be left. The
  // nearest ones say the most about the root.
  void addGuards() {
    unsigned guards = 0;
    for (unsigned k = 0; k + 1 < chain.size() &&
                         k < minotaur::config::slicer_max_blocks &&
                         guards < minotaur::config::slicer_max_guards; ++k) {
      if (links.count(k))
        continue;
      if (copyLink(k, [](const Link &link) { return link.can_be_left; }))
        ++guards;
    }
  }

  // A copy of a freeze makes a choice of its own. That is only invisible if
  // the original's choice is seen by nothing but copied instructions that
  // lead to the root, which the rewrite replaces. Otherwise the freeze
  // stays outside the slice. Dropping one can expose another, so repeat.
  void dropVisibleFreezes() {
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
  }

  // Keeps only what earns its place: the instructions that the root and
  // the branches of the copied links read, and the links that hold one of
  // them or can be left. Dropping a link frees its conditions, so repeat.
  void prune() {
    for (;;) {
      SmallPtrSet<Instruction*, 32> needed;
      SmallVector<Instruction*, 32> stack;
      auto need = [&](Value *value) {
        auto *i = dyn_cast_or_null<Instruction>(value);
        if (i && copied.count(i) && needed.insert(i).second)
          stack.push_back(i);
      };
      need(root);
      forEachBranch([&](BasicBlock *bb, const Link &) {
        need(getCondition(bb->getTerminator()));
      });
      while (!stack.empty()) {
        Instruction *i = stack.pop_back_val();
        auto *phi = dyn_cast<PHINode>(i);
        for (unsigned idx = 0; idx < i->getNumOperands(); ++idx)
          if (!phi || linkAbove(i->getParent())
                        ->branchesIn(phi->getIncomingBlock(idx)))
            need(i->getOperand(idx));
      }

      SmallPtrSet<const Link*, 8> in_use;
      for (Instruction *i : needed) {
        BasicBlock *bb = i->getParent();
        if (!level.count(bb) || isa<PHINode>(i))
          in_use.insert(linkAbove(bb));
      }
      bool dropped = false;
      for (auto &[k, link] : links) {
        if (link && !link->can_be_left && !in_use.count(&*link)) {
          link.reset();
          dropped = true;
        }
      }
      if (!dropped) {
        copied = std::move(needed);
        return;
      }
    }
  }

public:
  Instruction *root;
  // The blocks that dominate the root's block, from the root's block up to
  // the entry of the function, and the level of each: how many links it is
  // above the root's block. The link at level k has chain[k] as its lower
  // block.
  vector<BasicBlock*> chain;
  DenseMap<BasicBlock*, unsigned> level;
  SmallPtrSet<Instruction*, 32> copied;

  Selection(DominatorTree &DT, Instruction *root) : DT(DT), root(root) {
    for (auto *node = DT.getNode(root->getParent()); node;
         node = node->getIDom()) {
      level[node->getBlock()] = chain.size();
      chain.push_back(node->getBlock());
    }
    blocks.insert(chain[0]);
  }

  // The level of the link that `bb` is the lower block or inside of. A
  // block behind the root's block, or one that never runs, is in no link.
  optional<unsigned> linkIndexOf(BasicBlock *bb) const {
    if (auto on_chain = level.find(bb); on_chain != level.end())
      return on_chain->second;
    if (!DT.isReachableFromEntry(bb))
      return nullopt;
    unsigned upper = level.lookup(DT.findNearestCommonDominator(bb,
                                                                   chain[0]));
    return upper == 0 ? nullopt : optional<unsigned>(upper - 1);
  }

  // The copied link in which `bb` is the lower block or inside.
  const Link* linkAbove(BasicBlock *bb) const {
    auto k = linkIndexOf(bb);
    auto known = k ? links.find(*k) : links.end();
    return known != links.end() && known->second &&
           known->second->blocks.count(bb) ? &*known->second : nullptr;
  }

  // The copied link that the terminator of `bb` belongs to: the one in
  // which `bb` is the upper block or inside.
  const Link* linkBelow(BasicBlock *bb) const {
    auto on_chain = level.find(bb);
    if (on_chain == level.end())
      return linkAbove(bb);
    if (on_chain->second == 0)
      return nullptr;
    auto known = links.find(on_chain->second - 1);
    return known != links.end() && known->second ? &*known->second : nullptr;
  }

  // Calls `fn` for every block whose terminator is copied, with its link,
  // from the root upwards.
  template <typename Fn>
  void forEachBranch(Fn fn) const {
    for (auto &[k, link] : links)
      if (link)
        for (BasicBlock *bb : link->order)
          if (bb != link->lower)
            fn(bb, *link);
  }

  // The copied links, from the root upwards.
  template <typename Fn>
  void forEachLink(Fn fn) const {
    for (auto &[k, link] : links)
      if (link)
        fn(k, *link);
  }

  bool run() {
    // the operand tree of the root, with the links it needs
    worklist.push({root, 0, true});
    harvest();
    if (!copied.count(root)) {
      debug() << "[slicer] the root cannot be copied, skipping\n";
      return false;
    }

    addGuards();

    // The branches of the copied links decide which way is taken, so what
    // they test is harvested like an operand of the root. The links are
    // settled at this point: a condition is not worth another one.
    forEachBranch([&](BasicBlock *bb, const Link &) {
      if (auto *cond =
            dyn_cast_or_null<Instruction>(getCondition(bb->getTerminator())))
        worklist.push({cond, 1, false});
    });
    harvest();

    dropVisibleFreezes();
    prune();
    return true;
  }
};

// Puts the operands of `c` into the order of `rank` wherever their order
// has no meaning, so that `add a, b` and `add b, a`, or `a < b` and
// `b > a`, are written the same way.
template <typename Rank>
void putInOrder(Instruction *c, Rank rank) {
  if (auto *phi = dyn_cast<PHINode>(c)) {
    vector<pair<BasicBlock*, Value*>> edges;
    for (unsigned idx = 0; idx < phi->getNumIncomingValues(); ++idx)
      edges.push_back({phi->getIncomingBlock(idx),
                       phi->getIncomingValue(idx)});
    stable_sort(edges.begin(), edges.end(), [&](auto &a, auto &b) {
      return rank(a.first) < rank(b.first);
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
}

} // namespace

namespace minotaur {

optional<pair<reference_wrapper<Function>, Instruction*>>
Slice::extractExpr(Value &v) {
  debug() << "[slicer] slicing value " << v << ">>>\n";

  assert(isa<Instruction>(&v) && "Expr to be extracted must be a Instruction");
  Instruction *root = cast<Instruction>(&v);

  // Unreachable code need not be in SSA form (an instruction may use itself)
  // and optimizing it is pointless.
  if (!DT.isReachableFromEntry(root->getParent())) {
    debug() << "[slicer] value is in an unreachable block, skipping\n";
    return nullopt;
  }

  Selection selection(DT, root);
  if (!selection.run())
    return nullopt;
  auto &chain = selection.chain;
  auto copied = [&](Instruction &i) { return selection.copied.count(&i); };

  // Step 1: lay the slice out, from the top of the chain down. A block of
  // the chain gets a copy if a copied link starts or ends at it; so does
  // the root's block. The order only depends on the shape of the code, so
  // the same code always gives the same slice.
  vector<BasicBlock*> blocks;
  {
    vector<bool> has_copy(chain.size() + 1);
    has_copy[0] = true;
    selection.forEachLink([&](unsigned k, const Link &) {
      has_copy[k] = has_copy[k + 1] = true;
    });
    for (unsigned k = chain.size(); k-- > 0;) {
      if (!has_copy[k])
        continue;
      // a link that ends here brings the blocks inside it
      if (const Link *above = selection.linkAbove(chain[k]))
        blocks.insert(blocks.end(), above->order.begin() + 1,
                      above->order.end());
      else
        blocks.push_back(chain[k]);
    }
  }

  // An instruction of the chain is settled when the next block of the
  // chain is reached. It is copied as straight-line code, into the nearest
  // block with a copy at or below its own, after the instructions of the
  // blocks above.
  auto &level = selection.level;
  DenseMap<BasicBlock*, vector<Instruction*>> straight_line;
  {
    vector<Instruction*> on_chain;
    for (Instruction *i : selection.copied)
      if (!isa<PHINode>(i) && level.count(i->getParent()))
        on_chain.push_back(i);
    std::sort(on_chain.begin(), on_chain.end(),
              [&](Instruction *a, Instruction *b) {
      unsigned la = level.lookup(a->getParent()),
               lb = level.lookup(b->getParent());
      return la != lb ? la > lb : a->comesBefore(b);
    });
    auto next_copy = blocks.begin();
    for (Instruction *i : on_chain) {
      while (!level.count(*next_copy) ||
             level.lookup(*next_copy) > level.lookup(i->getParent()))
        ++next_copy;
      straight_line[*next_copy].push_back(i);
    }
  }

  // Step 2: copy.
  LLVMContext &ctx = f.getContext();
  if (!m) {
    m = std::make_unique<Module>("", ctx);
    m->setDataLayout(f.getParent()->getDataLayout());
  }

  ValueToValueMapTy vmap;
  for (BasicBlock *bb : blocks)
    vmap[bb] = BasicBlock::Create(ctx);
  auto newBlock = [&](BasicBlock *bb) { return cast<BasicBlock>(vmap[bb]); };

  // Where execution leaves the ways to the root.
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
    // only the edges of its link lead to a copied phi
    if (auto *phi = dyn_cast<PHINode>(c)) {
      const Link *above = selection.linkAbove(i->getParent());
      for (unsigned idx = phi->getNumIncomingValues(); idx-- > 0;)
        if (!above->branchesIn(phi->getIncomingBlock(idx)))
          phi->removeIncomingValue(idx, false);
    }
  };

  for (unsigned idx = 0; idx < blocks.size(); ++idx) {
    BasicBlock *bb = blocks[idx], *nb = newBlock(bb);

    if (!level.count(bb)) {
      for (Instruction &i : *bb)
        if (copied(i))
          copyValue(&i, nb);
    } else {
      for (PHINode &phi : bb->phis())
        if (copied(phi))
          copyValue(&phi, nb);
      for (Instruction *i : straight_line[bb])
        copyValue(i, nb);
    }

    if (idx + 1 == blocks.size()) {
      ReturnInst::Create(ctx, vmap[root], nb);
    } else if (const Link *below = selection.linkBelow(bb)) {
      // a branch of the link: where it leads out, the slice stops
      Instruction *term = copy(bb->getTerminator(), nb);
      term->dropUnknownNonDebugMetadata();
      for (unsigned succ = 0; succ < term->getNumSuccessors(); ++succ)
        if (!below->leadsTo(term->getSuccessor(succ)))
          term->setSuccessor(succ, getSink());
    } else {
      // the link below is skipped: on to the next block of the chain
      UncondBrInst::Create(newBlock(blocks[idx + 1]), nb);
    }
  }

  // Step 3: whatever a copy still reads from the function is a parameter.
  // Parameters are numbered in the order they are first read, after the
  // operands have been put in order.
  vector<Value*> inputs;
  DenseMap<Value*, unsigned> input_index;
  DenseMap<Value*, unsigned> place;
  for (unsigned idx = 0; idx < clones.size(); ++idx)
    place[clones[idx]] = idx;
  for (unsigned idx = 0; idx < blocks.size(); ++idx)
    place[newBlock(blocks[idx])] = idx;

  // copied values and blocks come first, in their order in the slice; then
  // the parameters known so far; then values that will become parameters,
  // which are numbered in whatever order they end up in; then constants
  auto rank = [&](Value *value) -> pair<unsigned, unsigned> {
    if (auto copy = place.find(value); copy != place.end())
      return { 0, copy->second };
    if (auto input = input_index.find(value); input != input_index.end())
      return { 1, input->second };
    return { isa<Constant>(value) ? 3u : 2u, 0 };
  };

  for (Instruction *c : clones) {
    RemapInstruction(c, vmap, RF_IgnoreMissingLocals);
    putInOrder(c, rank);
    for (auto &op : c->operands()) {
      if (!isa<Argument>(op) && (!isa<Instruction>(op) || place.count(op)))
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

  for (BasicBlock *bb : blocks)
    newBlock(bb)->insertInto(F);
  if (sink)
    sink->insertInto(F);

  // Step 4: names. They say what a value is and never depend on the
  // original function, so equal code gives equal slices. A copied value is
  // named after what computes it, followed by its level among the copied
  // values; that number alone makes it unique. Inputs, ghost inputs and
  // blocks are numbered on their own under prefixes that no instruction
  // has.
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

  setName(newBlock(blocks[0]), "entry");
  for (unsigned idx = 1; idx < blocks.size(); ++idx)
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

  debug() << "[slicer] " << selection.copied.size() << " instruction(s) in "
          << blocks.size() << " block(s)\n"
          << *F << "\n" << "<<< end of %" << v.getName() << " <<<\n";

  return pair<reference_wrapper<Function>, Instruction*>(*F,
    cast<Instruction>(vmap[root]));
}

} // namespace minotaur
