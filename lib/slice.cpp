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
// A parameter carries what the function knows about the value it stands
// for, so that a rewrite may rely on it.
//
// What is copied. Only instructions that are a fixed function of their
// operands. A freeze is one only if nothing outside the slice sees what it
// picked.

#include "config.h"
#include "slice.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/SimplifyQuery.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/KnownFPClass.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include <algorithm>
#include <map>
#include <optional>
#include <queue>
#include <string>
#include <vector>

using namespace llvm;
using namespace std;
namespace config = minotaur::config;

using debug = config::DebugStream<&config::debug_slicer>;

namespace {

// The slicer only handles integers, IEEE floating-point numbers and
// fixed-length vectors of those. Everything else (pointers, tokens,
// aggregates, scalable vectors, x86_fp80, ppc_fp128, ...) is left out, so an
// unfamiliar type is skipped instead of producing an invalid slice.
bool isSupportedTy(Type *ty) {
  if (auto *vty = dyn_cast<FixedVectorType>(ty))
    ty = vty->getElementType();
  return ty->isIntegerTy() || ty->isIEEELikeFPTy();
}

// A constant that only makes sense inside the original module.
bool isBoundToModule(Value *v) {
  auto *c = dyn_cast<Constant>(v);
  return c && (isa<GlobalValue>(c) || isa<ConstantExpr>(c) ||
               c->containsConstantExpression());
}

// True if `i` can be copied: its value must be a fixed function of operands
// that a slice can hold. A call has to be to an intrinsic, without operand
// bundles (e.g. a convergence token), which are not arguments.
bool isCopyable(Instruction *i, DominatorTree &DT) {
  auto *call = dyn_cast<CallBase>(i);
  if (call && (!isa<IntrinsicInst>(call) || call->hasOperandBundles()))
    return false;
  if (!DT.isReachableFromEntry(i->getParent()) ||
      !isSupportedTy(i->getType()) || i->mayReadOrWriteMemory() ||
      i->mayThrow())
    return false;
  return all_of(call ? call->args() : i->operands(), [](Use &op) {
    return !isBoundToModule(op) && isSupportedTy(op->getType());
  });
}

// The value a terminator branches on, if any.
Value* getCondition(Instruction *term) {
  if (auto *br = dyn_cast<CondBrInst>(term))
    return br->getCondition();
  if (auto *sw = dyn_cast<SwitchInst>(term))
    return sw->getCondition();
  return nullptr;
}

// One link of the dominator chain: the blocks on the ways from `upper` to
// `lower`, both included. `upper` is the immediate dominator of `lower`.
struct Link {
  BasicBlock *upper, *lower;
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

// The link above `lower`, if it can be copied: it must not be too large,
// must have no way in except at its ends and no cycle, and its blocks must
// end in a branch or a switch that can be copied.
optional<Link> findLinkAbove(BasicBlock *lower, DominatorTree &DT) {
  Link link = { DT.getNode(lower)->getIDom()->getBlock(), lower, {}, {} };
  link.blocks.insert(lower);
  auto fail = [&](const char *why) {
    debug() << "[slicer] the link above " << lower->getName() << " " << why
            << "\n";
    return nullopt;
  };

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
      if (!DT.isReachableFromEntry(pred) ||
          (bb == lower && DT.dominates(lower, pred)))
        continue;
      if (DT.dominates(lower, pred))
        return fail("is entered from below");
      if (!link.blocks.insert(pred).second)
        continue;
      if (link.blocks.size() > config::slicer_max_blocks)
        return fail("is too large");
      worklist.push_back(pred);
    }
  }

  DenseMap<BasicBlock*, unsigned> pending;
  for (BasicBlock *bb : link.blocks) {
    if (bb == lower)
      continue;
    Instruction *term = bb->getTerminator();
    Value *cond = getCondition(term);
    if (cond ? isBoundToModule(cond) : !isa<UncondBrInst>(term))
      return fail("has a block that does not end in a branch or a switch");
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
  for (unsigned next = 0; next < link.order.size(); ++next)
    if (link.order[next] != lower)
      for (BasicBlock *succ : successors(link.order[next]))
        if (link.leadsTo(succ) && --pending[succ] == 0)
          link.order.push_back(succ);
  if (link.order.size() != link.blocks.size())
    return fail("has a cycle");
  return link;
}

// Decides what a slice of `root` copies: which instructions, and which
// links of the dominator chain.
struct Selection {
  DominatorTree &DT;
  Instruction *root;
  // The blocks that dominate the root's block, from the root's block up to
  // the entry of the function, and the level of each: how many links it is
  // above the root's block. The link at level k has chain[k] as its lower
  // block.
  vector<BasicBlock*> chain;
  DenseMap<BasicBlock*, unsigned> level;
  // The links that were looked at, by level; empty if not copied. For each
  // block of a copied link, `above` is the link that ends at it or goes
  // through it, and `below` the one that its terminator belongs to.
  map<unsigned, optional<Link>> links;
  DenseMap<BasicBlock*, const Link*> above, below;
  SmallPtrSet<Instruction*, 32> copied;

  struct Candidate {
    Instruction *inst;
    unsigned depth;
    // whether a link may be copied for its sake
    bool worth_a_link;
  };
  queue<Candidate> worklist;
  SmallPtrSet<Instruction*, 32> seen;

  Selection(DominatorTree &DT, Instruction *root) : DT(DT), root(root) {
    for (auto *node = DT.getNode(root->getParent()); node;
         node = node->getIDom()) {
      level[node->getBlock()] = chain.size();
      chain.push_back(node->getBlock());
    }
  }

  // The link at level k. One that has not been looked at is copied if
  // `copy_it` says so, the slice has room for its blocks, and, for a guard,
  // it can be left.
  const Link* link(unsigned k, bool copy_it, bool as_guard = false) {
    auto known = links.find(k);
    if (known == links.end()) {
      if (!copy_it)
        return nullptr;
      optional<Link> fresh;
      if (k + 1 < chain.size())
        fresh = findLinkAbove(chain[k], DT);
      if (fresh && (below.size() + fresh->blocks.size() >
                      config::slicer_max_blocks ||
                    (as_guard && !fresh->can_be_left)))
        fresh.reset();
      known = links.emplace(k, std::move(fresh)).first;
      if (auto &kept = known->second)
        for (BasicBlock *bb : kept->blocks) {
          if (bb != kept->upper)
            above[bb] = &*kept;
          if (bb != kept->lower)
            below[bb] = &*kept;
        }
    }
    return known->second ? &*known->second : nullptr;
  }

  // Tries to add `i` to the slice. An instruction in a block of the chain
  // is copied as straight-line code. A phi, or an instruction inside a
  // link, needs the link above its block. A phi picks its value by the edge
  // that was taken, and the link replays every edge into its block but the
  // back edge of a loop that the block heads; such a phi is not copied.
  bool accept(Instruction *i, bool worth_a_link) {
    BasicBlock *bb = i->getParent();
    if (!isCopyable(i, DT) ||
        (bb == chain[0] && i != root && !i->comesBefore(root)))
      return false;
    bool on_chain = level.count(bb), is_phi = isa<PHINode>(i);
    if (on_chain && !is_phi)
      return true;
    if (is_phi && any_of(predecessors(bb), [&](BasicBlock *pred) {
          return DT.isReachableFromEntry(pred) && DT.dominates(bb, pred);
        }))
      return false;

    // a block behind the root's block is in no link
    unsigned k = level.lookup(DT.findNearestCommonDominator(bb, chain[0]));
    if (!on_chain && k-- == 0)
      return false;
    const Link *l = link(k, worth_a_link);
    return l && l->blocks.count(bb);
  }

  void harvest() {
    for (; !worklist.empty(); worklist.pop()) {
      Candidate c = worklist.front();
      if (c.depth >= config::slicer_max_depth || !seen.insert(c.inst).second ||
          !accept(c.inst, c.worth_a_link))
        continue;
      copied.insert(c.inst);
      for (auto &op : c.inst->operands())
        if (auto *op_i = dyn_cast<Instruction>(op))
          worklist.push({op_i, c.depth + 1, c.worth_a_link});
    }
  }

  // A copy of a freeze makes a choice of its own. That is only invisible if
  // the original's choice is seen by nothing but copied instructions that
  // lead to the root, which the rewrite replaces.
  bool seenOnlyThroughRoot(Instruction *fr) {
    SmallVector<Instruction*, 8> stack = { fr };
    SmallPtrSet<Instruction*, 8> visited;
    while (!stack.empty())
      for (User *u : stack.pop_back_val()->users()) {
        auto *user = dyn_cast<Instruction>(u);
        if (!user || !copied.count(user))
          return false;
        if (user != root && visited.insert(user).second)
          stack.push_back(user);
      }
    return true;
  }

  bool run() {
    // the operand tree of the root, with the links it needs
    worklist.push({root, 0, true});
    harvest();
    if (!copied.count(root))
      return false;

    // Guards: links that no value needs, but that can be left. The nearest
    // ones say the most about the root.
    SmallVector<unsigned, 4> guards;
    for (unsigned k = 0; k + 1 < chain.size() &&
                         k < config::slicer_max_blocks &&
                         guards.size() < config::slicer_max_guards; ++k)
      if (!links.count(k) && link(k, true, true))
        guards.push_back(k);

    // The branches of the copied links decide which way is taken, so what
    // they test is harvested like an operand of the root. The links are
    // settled at this point: a condition is not worth another one.
    for (auto &[bb, link] : below)
      if (auto *cond =
            dyn_cast_or_null<Instruction>(getCondition(bb->getTerminator())))
        worklist.push({cond, 1, false});
    harvest();

    // A freeze that other code sees stays outside the slice. Dropping one
    // can expose another, so repeat.
    for (bool changed = true; changed;) {
      changed = false;
      for (Instruction *i : SmallVector<Instruction*, 32>(copied.begin(),
                                                           copied.end()))
        if (isa<FreezeInst>(i) && i != root && !seenOnlyThroughRoot(i)) {
          debug() << "[slicer] other code sees the choice of" << *i << "\n";
          changed |= copied.erase(i);
        }
    }

    // A guard says something about the root only if what it tests is tied
    // to what the root reads, directly or through other values. One that
    // tests unrelated values is dropped again.
    DenseMap<Value*, Value*> tied;
    auto group = [&](Value *v) {
      for (Value *next; (next = tied.lookup(v)) && next != v;)
        v = next;
      return v;
    };
    auto tie = [&](Value *a, Value *b) {
      if (isa<Instruction>(a) || isa<Argument>(a))
        tied[group(a)] = group(b);
    };
    for (Instruction *i : copied)
      for (Value *op : i->operands())
        tie(op, i);
    for (auto &[bb, link] : below)
      if (Value *cond = getCondition(bb->getTerminator()))
        tie(cond, link->lower);
    for (unsigned k : guards) {
      if (group(chain[k]) == group(root))
        continue;
      for (BasicBlock *bb : links[k]->blocks) {
        if (above.lookup(bb) == &*links[k])
          above.erase(bb);
        if (below.lookup(bb) == &*links[k])
          below.erase(bb);
      }
      links[k].reset();
    }

    // Keep only what the root and the copied branches read. An instruction
    // can have lost its last reader: a freeze that stays outside, or an
    // edge into a phi that is not part of its link.
    SmallPtrSet<Instruction*, 32> needed;
    SmallVector<Instruction*, 32> stack;
    auto need = [&](Value *value) {
      auto *i = dyn_cast_or_null<Instruction>(value);
      if (i && copied.count(i) && needed.insert(i).second)
        stack.push_back(i);
    };
    need(root);
    for (auto &[bb, link] : below)
      need(getCondition(bb->getTerminator()));
    while (!stack.empty()) {
      Instruction *i = stack.pop_back_val();
      auto *phi = dyn_cast<PHINode>(i);
      for (unsigned idx = 0; idx < i->getNumOperands(); ++idx)
        if (!phi || above.lookup(i->getParent())
                      ->branchesIn(phi->getIncomingBlock(idx)))
          need(i->getOperand(idx));
    }
    copied = std::move(needed);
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
  } else if (auto *cmp = dyn_cast<CmpInst>(c)) {
    // with nothing to tell the operands apart, write it as "less than"
    auto first = rank(c->getOperand(0)), second = rank(c->getOperand(1));
    if (second < first ||
        (first == second && cmp->getSwappedPredicate() > cmp->getPredicate()))
      cmp->swapOperands();
  } else if (c->isCommutative() &&
             rank(c->getOperand(1)) < rank(c->getOperand(0))) {
    c->getOperandUse(0).swap(c->getOperandUse(1));
  }
}

// The name of a copied value, without its number: the instruction, or the
// intrinsic it calls ("add", "icmp", "smax", "x86_avx2_pavg_b"). It never
// ends in a digit, so the number that follows can be told apart, and never
// is one of the prefixes used for inputs and blocks.
string nameAfter(Instruction *i) {
  string name = i->getOpcodeName();
  if (auto *call = dyn_cast<IntrinsicInst>(i)) {
    // "llvm.smax.i32" is the intrinsic "llvm.smax"
    name = Intrinsic::getBaseName(call->getIntrinsicID()).substr(5).str();
    replace(name.begin(), name.end(), '.', '_');
  }
  if (name == "in" || name == "ghost" || name == "bb" || name == "entry" ||
      name == "sink" || isdigit(static_cast<unsigned char>(name.back())))
    name += "_";
  return name;
}

} // namespace

namespace minotaur {

optional<pair<reference_wrapper<Function>, Instruction*>>
Slice::extractExpr(Value &v) {
  debug() << "[slicer] slicing value " << v << ">>>\n";
  Instruction *root = cast<Instruction>(&v);

  // Unreachable code need not be in SSA form (an instruction may use itself)
  // and optimizing it is pointless.
  Selection selection(DT, root);
  if (!DT.isReachableFromEntry(root->getParent()) || !selection.run()) {
    debug() << "[slicer] the root cannot be copied, skipping\n";
    return nullopt;
  }
  auto &level = selection.level;
  auto &copied = selection.copied;

  // Step 1: lay the slice out, from the top of the chain down: the blocks
  // of the copied links, and the root's block. The order only depends on
  // the shape of the code, so the same code always gives the same slice.
  vector<BasicBlock*> blocks;
  for (auto &[k, link] : reverse(selection.links)) {
    if (!link)
      continue;
    if (blocks.empty() || blocks.back() != link->upper)
      blocks.push_back(link->upper);
    blocks.insert(blocks.end(), link->order.begin() + 1, link->order.end());
  }
  if (blocks.empty() || blocks.back() != root->getParent())
    blocks.push_back(root->getParent());

  // An instruction of the chain is settled when the next block of the
  // chain is reached. It is copied as straight-line code, into the nearest
  // block with a copy at or below its own, after the instructions of the
  // blocks above.
  vector<Instruction*> straight_line;
  for (Instruction *i : copied)
    if (!isa<PHINode>(i) && level.count(i->getParent()))
      straight_line.push_back(i);
  std::sort(straight_line.begin(), straight_line.end(),
            [&](Instruction *a, Instruction *b) {
    unsigned la = level.lookup(a->getParent()),
             lb = level.lookup(b->getParent());
    return la != lb ? la > lb : a->comesBefore(b);
  });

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
  // where execution leaves the ways to the root
  BasicBlock *sink = BasicBlock::Create(ctx, "sink");
  new UnreachableInst(ctx, sink);

  vector<Instruction*> clones;
  auto copy = [&](Instruction *i, BasicBlock *into) {
    Instruction *c = i->clone();
    // a debug location names the original function, and would make two
    // otherwise identical slices look different
    c->setDebugLoc(DebugLoc());
    c->insertInto(into, into->end());
    clones.push_back(c);
    vmap[i] = c;
    mapping[c] = i;

    if (auto *call = dyn_cast<IntrinsicInst>(i)) {
      Function *callee = call->getCalledFunction();
      vmap[callee] = m->getOrInsertFunction(callee->getName(),
                                            callee->getFunctionType(),
                                            callee->getAttributes())
                       .getCallee();
    }
    // only the edges of its link lead to a copied phi
    if (auto *phi = dyn_cast<PHINode>(c))
      for (unsigned idx = phi->getNumIncomingValues(); idx-- > 0;)
        if (!selection.above.lookup(i->getParent())
               ->branchesIn(phi->getIncomingBlock(idx)))
          phi->removeIncomingValue(idx, false);
    return c;
  };

  auto next_straight = straight_line.begin();
  for (unsigned idx = 0; idx < blocks.size(); ++idx) {
    BasicBlock *bb = blocks[idx], *nb = newBlock(bb);
    // a block of the chain: its phis, then the straight-line code so far;
    // a block inside a link: what was copied of it
    bool on_chain = level.count(bb);
    for (Instruction &i : on_chain ? make_range(bb->begin(),
                                                bb->getFirstNonPHIIt())
                                   : make_range(bb->begin(), bb->end()))
      if (copied.count(&i))
        copy(&i, nb);
    while (on_chain && next_straight != straight_line.end() &&
           level.lookup((*next_straight)->getParent()) >= level.lookup(bb))
      copy(*next_straight++, nb);

    if (idx + 1 == blocks.size()) {
      ReturnInst::Create(ctx, vmap[root], nb);
    } else if (const Link *below = selection.below.lookup(bb)) {
      // a branch of the link: where it leads out, the slice stops
      Instruction *term = copy(bb->getTerminator(), nb);
      term->dropUnknownNonDebugMetadata();
      for (unsigned succ = 0; succ < term->getNumSuccessors(); ++succ)
        if (!below->leadsTo(term->getSuccessor(succ)))
          term->setSuccessor(succ, sink);
    } else {
      // the link below is skipped: on to the next block of the chain
      UncondBrInst::Create(newBlock(blocks[idx + 1]), nb);
    }
  }

  // Step 3: whatever a copy still reads from the function is a parameter.
  // Parameters are numbered in the order they are first read, after the
  // operands have been put in order: copied values and blocks first, as
  // they come in the slice; then the parameters known so far; then values
  // that will become parameters, in whatever order they end up in; then
  // constants.
  vector<Value*> inputs;
  vector<Type*> input_types;
  DenseMap<Value*, unsigned> input_index, place;
  for (Instruction *c : clones)
    place.try_emplace(c, place.size());
  for (BasicBlock *bb : blocks)
    place.try_emplace(newBlock(bb), place.size());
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
    for (Value *op : c->operands())
      if ((isa<Argument>(op) || (isa<Instruction>(op) && !place.count(op))) &&
          input_index.try_emplace(op, inputs.size()).second) {
        inputs.push_back(op);
        input_types.push_back(op->getType());
      }
  }

  Function *F = Function::Create(
      FunctionType::get(root->getType(), input_types, false),
      GlobalValue::ExternalLinkage, "cut", *m);
  // the attribute that changes what an instruction computes
  if (f.hasFnAttribute(Attribute::DenormalFPEnv))
    F->addFnAttr(f.getFnAttribute(Attribute::DenormalFPEnv));
  for (BasicBlock *bb : blocks)
    newBlock(bb)->insertInto(F);
  if (pred_empty(sink))
    delete sink;
  else
    sink->insertInto(F);

  // Step 4: names. They say what a value is and never depend on the
  // original function, so equal code gives equal slices. A copied value is
  // named after what computes it, followed by its position among the copied
  // values; that number alone makes it unique. Inputs, ghost inputs and
  // blocks are numbered on their own under prefixes that no instruction
  // has. LLVM changes a name that is already taken, which must not happen.
  bool renamed = false;
  auto setName = [&](Value *value, const string &name) {
    value->setName(name);
    renamed |= value->getName() != name;
  };
  unsigned values = 0, reals = 0, ghosts = 0;
  for (Instruction *c : clones)
    if (!c->getType()->isVoidTy())
      setName(c, nameAfter(c) + to_string(values++));
  for (unsigned idx = 0; idx < blocks.size(); ++idx)
    setName(newBlock(blocks[idx]), idx ? "bb" + to_string(idx) : "entry");
  for (unsigned idx = 0; idx < inputs.size(); ++idx) {
    Argument *arg = F->getArg(idx);
    mapping[arg] = inputs[idx];
    // an input that does not dominate the root does not exist there
    auto *input_i = dyn_cast<Instruction>(inputs[idx]);
    bool ghost = input_i && !DT.dominates(input_i, root);
    if (ghost)
      arg->addAttr(Attribute::get(ctx, GhostAttribute));
    setName(arg, ghost ? "ghost" + to_string(ghosts++)
                       : "in" + to_string(reals++));

    // What the function knows about an input, the slice knows as well: that
    // it is well defined, a range for an integer, the classes a floating-
    // point number cannot be in. For a real input this may rely on the code
    // that leads to the root.
    SimplifyQuery known(f.getDataLayout(), &DT, nullptr,
                        ghost ? nullptr : root);
    if (isGuaranteedNotToBeUndefOrPoison(inputs[idx], nullptr, known.CtxI,
                                         &DT))
      arg->addAttr(Attribute::NoUndef);
    if (arg->getType()->isIntOrIntVectorTy()) {
      ConstantRange range = computeConstantRange(inputs[idx], false, known);
      if (!range.isFullSet() && !range.isEmptySet())
        arg->addAttr(Attribute::get(ctx, Attribute::Range, range));
    } else if (FPClassTest classes =
                 computeKnownFPClass(inputs[idx], fcAllFlags, known)
                   .getKnownFPClasses(); classes != fcAllFlags) {
      arg->addAttr(Attribute::getWithNoFPClass(ctx, ~classes & fcAllFlags));
    }
    inputs[idx]->replaceUsesWithIf(arg, [&](Use &use) {
      return place.count(use.getUser());
    });
  }

  // The construction keeps every definition above its uses, and gives every
  // value a name of its own. Check both anyway: a malformed slice must never
  // stop the compilation, and a changed name would make the slice depend on
  // more than its code.
  if (renamed || verifyFunction(*F, &config::dbg())) {
    debug() << *F << "[slicer] illformed function generated, skipping\n";
    F->eraseFromParent();
    return nullopt;
  }

  debug() << "[slicer] " << copied.size() << " instruction(s) in "
          << blocks.size() << " block(s)\n"
          << *F << "\n" << "<<< end of %" << v.getName() << " <<<\n";
  return pair<reference_wrapper<Function>, Instruction*>(*F,
    cast<Instruction>(vmap[root]));
}

} // namespace minotaur
