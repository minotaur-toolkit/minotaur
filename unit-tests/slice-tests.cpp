// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.

#include "gtest/gtest.h"
#include "config.h"
#include "slice.h"
#include "slice-check.h"

#include "llvm/AsmParser/Parser.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace llvm;
using namespace minotaur;

namespace {

struct SliceResult {
  bool Sliced = false;
  std::string Text;
};

// Slices the instruction called `Root` in the function `f` of `IR`. `Prepare`
// may change the function before it is sliced.
SliceResult slice(const char *IR, const char *Root,
                  std::function<void(Function &)> Prepare = {}) {
  LLVMContext Ctx;
  SMDiagnostic Err;
  std::unique_ptr<Module> M = parseAssemblyString(IR, Err, Ctx);
  if (!M) {
    ADD_FAILURE() << "test IR does not parse: " << Err.getMessage().str();
    return {};
  }
  Function *F = M->getFunction("f");
  if (!F) {
    ADD_FAILURE() << "test IR has no function f";
    return {};
  }

  if (Prepare)
    Prepare(*F);

  DominatorTree DT(*F);

  for (Instruction &I : instructions(*F)) {
    if (I.getName() != Root)
      continue;
    Slice S(*F, DT);
    auto Cut = S.extractExpr(I);
    if (!Cut)
      return {};
    SliceResult R;
    R.Sliced = true;
    EXPECT_FALSE(verifyFunction(Cut->first.get(), &errs()));
    raw_string_ostream OS(R.Text);
    Cut->first.get().print(OS);
    return R;
  }
  ADD_FAILURE() << "no instruction named " << Root;
  return {};
}

TEST(SliceTest, SlicesStraightLineIntegerCode) {
  auto R = slice(R"(
    define i32 @f(i32 %x, i32 %y) {
      %a = add i32 %x, %y
      %r = sub i32 %a, %y
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_NE(R.Text.find("add i32"), std::string::npos);
  EXPECT_NE(R.Text.find("sub i32"), std::string::npos);
}

TEST(SliceTest, SlicesFixedVectorsAndFloats) {
  EXPECT_TRUE(slice(R"(
    define <4 x float> @f(<4 x float> %x, <4 x float> %y) {
      %r = fadd <4 x float> %x, %y
      ret <4 x float> %r
    })", "r").Sliced);
}

TEST(SliceTest, SkipsTokenValues) {
  EXPECT_FALSE(slice(R"(
    declare i32 @personality(...)
    declare void @g()
    define void @f() personality ptr @personality {
    entry:
      invoke void @g() to label %done unwind label %pad
    pad:
      %r = landingpad token cleanup
      br label %done
    done:
      ret void
    })", "r").Sliced);
}

TEST(SliceTest, SkipsCallsWithOperandBundles) {
  auto R = slice(R"(
    declare token @llvm.experimental.convergence.entry()
    declare i32 @llvm.ctpop.i32(i32)
    define i32 @f(i32 %x) convergent {
      %t = call token @llvm.experimental.convergence.entry()
      %c = call i32 @llvm.ctpop.i32(i32 %x) [ "convergencectrl"(token %t) ]
      %r = add i32 %c, 1
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(R.Text.find("ctpop"), std::string::npos);
}

TEST(SliceTest, SkipsUnreachableBlocks) {
  EXPECT_FALSE(slice(R"(
    define i32 @f() {
    entry:
      ret i32 0
    dead:
      %r = add i32 %r, 1
      br label %dead
    })", "r").Sliced);
}

TEST(SliceTest, IgnoresUnreachableBlocksBetweenDefinitionAndUse) {
  auto R = slice(R"(
    define i32 @f(i32 %x, i1 %c) {
    entry:
      br label %mid
    mid:
      %t = add i32 %x, 1
      br i1 %c, label %left, label %right
    left:
      br label %final
    dead:
      br label %final
    right:
      br label %final
    final:
      %r = mul i32 %t, %x
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_NE(R.Text.find("add i32"), std::string::npos) << R.Text;
  EXPECT_EQ(R.Text.find("switch"), std::string::npos) << R.Text;
}

TEST(SliceTest, SkipsAggregateValues) {
  EXPECT_FALSE(slice(R"(
    @gv = external global i8
    define [2 x ptr] @f() {
      %r = freeze [2 x ptr] [ptr null, ptr @gv]
      ret [2 x ptr] %r
    })", "r").Sliced);
  EXPECT_FALSE(slice(R"(
    define [2 x i32] @f([2 x i32] %x) {
      %r = freeze [2 x i32] %x
      ret [2 x i32] %r
    })", "r").Sliced);
}

TEST(SliceTest, SkipsScalableVectors) {
  EXPECT_FALSE(slice(R"(
    declare <vscale x 4 x i32> @llvm.stepvector.nxv4i32()
    define <vscale x 4 x i32> @f() {
      %r = call <vscale x 4 x i32> @llvm.stepvector.nxv4i32()
      ret <vscale x 4 x i32> %r
    })", "r").Sliced);
}

TEST(SliceTest, SkipsUnsupportedFloatingPointTypes) {
  EXPECT_FALSE(slice(R"(
    define x86_fp80 @f(x86_fp80 %x) {
      %r = fneg x86_fp80 %x
      ret x86_fp80 %r
    })", "r").Sliced);
}

const char *BranchOnCompare = R"(
  define i32 @f(i32 %x, i32 %y) {
  entry:
    %t = mul i32 %x, 3
    %c = icmp sgt i32 %y, 7
    br i1 %c, label %a, label %b
  a:
    %p = add i32 %t, 1
    br label %join
  b:
    br label %join
  join:
    %r = phi i32 [ %p, %a ], [ %t, %b ]
    ret i32 %r
  })";

TEST(SliceTest, DropsDebugLocations) {
  auto R = slice(R"(
    define i32 @f(i32 %x, i32 %y) !dbg !4 {
      %a = add i32 %x, %y, !dbg !7
      %r = sub i32 %a, %y, !dbg !8
      ret i32 %r, !dbg !8
    }
    !llvm.dbg.cu = !{!0}
    !llvm.module.flags = !{!2, !3}
    !0 = distinct !DICompileUnit(language: DW_LANG_C99, file: !1, emissionKind: FullDebug)
    !1 = !DIFile(filename: "t.c", directory: "/")
    !2 = !{i32 2, !"Dwarf Version", i32 4}
    !3 = !{i32 2, !"Debug Info Version", i32 3}
    !4 = distinct !DISubprogram(name: "f", scope: !1, file: !1, line: 1, type: !5, unit: !0)
    !5 = !DISubroutineType(types: !6)
    !6 = !{}
    !7 = !DILocation(line: 2, column: 3, scope: !4)
    !8 = !DILocation(line: 3, column: 3, scope: !4)
    )", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(R.Text.find("!dbg"), std::string::npos) << R.Text;
}

TEST(SliceTest, RootBlockMayEndInAnyTerminator) {
  auto Switch = slice(R"(
    define i32 @f(i32 %x, i32 %y) {
    entry:
      %a = add i32 %x, %y
      %r = sub i32 %a, %y
      switch i32 %r, label %one [ i32 0, label %two ]
    one:
      ret i32 1
    two:
      ret i32 2
    })", "r");
  ASSERT_TRUE(Switch.Sliced);
  EXPECT_NE(Switch.Text.find("sub i32"), std::string::npos);

  EXPECT_TRUE(slice(R"(
    declare void @g(i32)
    define void @f(i32 %x, i32 %y) {
      %r = sub i32 %x, %y
      call void @g(i32 %r)
      unreachable
    })", "r").Sliced);
}

// ---- The shape of a slice: links of the dominator chain, inputs ----

unsigned count(const std::string &Text, const char *Needle) {
  unsigned N = 0;
  for (size_t Pos = Text.find(Needle); Pos != std::string::npos;
       Pos = Text.find(Needle, Pos + 1))
    ++N;
  return N;
}

std::string signature(const SliceResult &R) {
  return R.Text.substr(0, R.Text.find('\n'));
}

TEST(SliceTest, DiamondIsCopiedWithItsBranch) {
  auto R = slice(R"(
    define i32 @f(i32 %x, i32 %y) {
    entry:
      %c = icmp sgt i32 %y, 7
      br i1 %c, label %a, label %b
    a:
      %p = add i32 %x, 1
      br label %join
    b:
      %q = shl i32 %y, 2
      br label %join
    join:
      %r = phi i32 [ %p, %a ], [ %q, %b ]
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  // one way in, decided by the copied compare: no selector, no free choice
  EXPECT_EQ(signature(R), "define i32 @cut(i32 %in0, i32 %in1) {") << R.Text;
  EXPECT_EQ(count(R.Text, "icmp sgt i32"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "= phi i32"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "switch"), 0u) << R.Text;
  EXPECT_EQ(count(R.Text, "sink"), 0u) << R.Text;
}

TEST(SliceTest, FollowsPhisOutsideTheRootBlock) {
  auto R = slice(R"(
    define i32 @f(i32 %x, i32 %y, i1 %c) {
    entry:
      br i1 %c, label %a, label %b
    a:
      %p = add i32 %x, 1
      br label %join
    b:
      %q = shl i32 %y, 2
      br label %join
    join:
      %m = phi i32 [ %p, %a ], [ %q, %b ]
      br label %tail
    tail:
      %r = xor i32 %m, %x
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "= phi i32"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "add i32"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "shl i32"), 1u) << R.Text;
}

TEST(SliceTest, ValueOfOneArmIsAGhostInput) {
  // %q only exists on the path through %b, so a rewrite of %r cannot use it;
  // %t is computed before the branch, so it can.
  auto R = slice(R"(
    declare i32 @g()
    define i32 @f(i32 %x, i1 %c) {
    entry:
      %t = call i32 @g()
      br i1 %c, label %a, label %b
    a:
      %p = add i32 %t, 1
      br label %join
    b:
      %q = call i32 @g()
      br label %join
    join:
      %r = phi i32 [ %p, %a ], [ %q, %b ]
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(signature(R), "define i32 @cut(i1 noundef %in0, i32 %in1, "
                          "i32 \"minotaur-ghost\" %ghost0) {") << R.Text;
}

TEST(SliceTest, ConditionOfOneArmIsAGhostInput) {
  // The inner branch tests a value that only exists in %a.
  auto R = slice(R"(
    declare i1 @g()
    define i32 @f(i32 %x, i1 %c) {
    entry:
      br i1 %c, label %a, label %join
    a:
      %d = call i1 @g()
      br i1 %d, label %a1, label %a2
    a1:
      br label %join
    a2:
      br label %join
    join:
      %r = phi i32 [ 1, %a1 ], [ 2, %a2 ], [ %x, %entry ]
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_NE(signature(R).find("i1 noundef \"minotaur-ghost\""),
            std::string::npos)
    << R.Text;
}

TEST(SliceTest, InstructionAboveALoopIsStraightLineCode) {
  // %t is computed once, before the loop; the root runs in every iteration.
  // Its block dominates the root, so %t is copied as straight-line
  // code in front of it.
  auto R = slice(R"(
    declare i1 @g()
    define i32 @f(i32 %x, i32 %y) {
    entry:
      %t = mul i32 %x, 3
      br label %loop
    loop:
      %i = phi i32 [ 0, %entry ], [ %next, %loop ]
      %next = add i32 %i, %t
      %r = xor i32 %next, %y
      %c = call i1 @g()
      br i1 %c, label %loop, label %exit
    exit:
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "mul i32"), 1u) << R.Text;
  // the phi of the loop header is a value like any other input
  EXPECT_EQ(count(R.Text, "= phi"), 0u) << R.Text;
  EXPECT_EQ(count(R.Text, "minotaur-ghost"), 0u) << R.Text;
  EXPECT_EQ(count(R.Text, "br "), 0u) << R.Text;
}

TEST(SliceTest, ALinkThatCanBeLeftIsKeptAsAGuard) {
  // The root only runs when %x is not zero, and the slice says so.
  auto R = slice(R"(
    define i32 @f(i32 %x, i32 %y) {
    entry:
      %t = mul i32 %y, 3
      %c = icmp eq i32 %x, 0
      br i1 %c, label %out, label %body
    body:
      %r = udiv i32 %t, %x
      ret i32 %r
    out:
      ret i32 0
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "icmp eq i32"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "label %sink"), 1u) << R.Text;
}

const char *GuardedLoop = R"(
  declare i1 @g()
  define i32 @f(i32 %x, i32 %y, i32 %n) {
  entry:
    %pos = icmp sgt i32 %n, 0
    br i1 %pos, label %check, label %out
  check:
    %nz = icmp ne i32 %x, 0
    br i1 %nz, label %loop, label %out
  loop:
    %i = phi i32 [ 0, %check ], [ %next, %loop ]
    %r = udiv i32 %y, %x
    %next = add i32 %i, 1
    %c = icmp slt i32 %next, %n
    br i1 %c, label %loop, label %out
  out:
    ret i32 0
  })";

TEST(SliceTest, GuardsFarAboveTheRootAreKept) {
  // The loop is only entered when %n is positive and %x is not zero. No
  // operand of the root comes from up there, but the slice keeps the test
  // of %x, which the root divides by.
  auto R = slice(GuardedLoop, "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "icmp ne i32"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "label %sink"), 1u) << R.Text;
  // the loop's own branch comes after the root and says nothing about it
  EXPECT_EQ(count(R.Text, "icmp slt i32"), 0u) << R.Text;
}

TEST(SliceTest, AGuardThatTestsUnrelatedValuesIsDropped) {
  // %n has nothing to do with what the root computes, so knowing that it
  // is positive is of no use to a rewrite.
  auto R = slice(GuardedLoop, "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "icmp sgt i32"), 0u) << R.Text;

  // tied to the root through another guard, it is kept
  auto Tied = slice(R"(
    define i32 @f(i32 %x, i32 %y, i32 %n) {
    entry:
      %pos = icmp sgt i32 %n, 0
      br i1 %pos, label %check, label %out
    check:
      %same = icmp eq i32 %x, %n
      br i1 %same, label %body, label %out
    body:
      %r = udiv i32 %y, %x
      ret i32 %r
    out:
      ret i32 0
    })", "r");
  ASSERT_TRUE(Tied.Sliced);
  EXPECT_EQ(count(Tied.Text, "icmp sgt i32"), 1u) << Tied.Text;
  EXPECT_EQ(count(Tied.Text, "icmp eq i32"), 1u) << Tied.Text;
}

TEST(SliceTest, NumberOfGuardsIsLimited) {
  unsigned Saved = config::slicer_max_guards;
  config::slicer_max_guards = 1;
  auto One = slice(GuardedLoop, "r");
  config::slicer_max_guards = 0;
  auto None = slice(GuardedLoop, "r");
  config::slicer_max_guards = Saved;
  ASSERT_TRUE(One.Sliced);
  ASSERT_TRUE(None.Sliced);
  EXPECT_EQ(count(One.Text, "icmp ne i32"), 1u) << One.Text;
  EXPECT_EQ(count(None.Text, "br "), 0u) << None.Text;
}

TEST(SliceTest, ALinkThatCannotBeLeftIsNoGuard) {
  // %join is reached whichever way the branch goes.
  auto R = slice(R"(
    define i32 @f(i32 %x, i32 %y, i1 %c) {
    entry:
      br i1 %c, label %a, label %join
    a:
      br label %join
    join:
      %r = add i32 %x, %y
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "br "), 0u) << R.Text;
}

TEST(SliceTest, ASwitchCanBeAGuard) {
  auto R = slice(R"(
    define i32 @f(i32 %x, i32 %y) {
    entry:
      switch i32 %x, label %out [ i32 3, label %body
                                  i32 5, label %body ]
    body:
      %r = mul i32 %x, %y
      ret i32 %r
    out:
      ret i32 0
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "switch i32"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "label %bb1"), 2u) << R.Text;
  EXPECT_EQ(count(R.Text, "label %sink"), 1u) << R.Text;
}

TEST(SliceTest, ConditionsCountAgainstTheDepthLimit) {
  unsigned Saved = config::slicer_max_depth;
  config::slicer_max_depth = 1;
  auto R = slice(BranchOnCompare, "r");
  config::slicer_max_depth = Saved;
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "icmp"), 0u) << R.Text;
}

TEST(SliceTest, SliceIsLimitedInSize) {
  const char *IR = R"(
    define i32 @f(i32 %x, i32 %y, i1 %c) {
    entry:
      br i1 %c, label %a, label %b
    a:
      %p = add i32 %x, 1
      br label %join
    b:
      br label %join
    join:
      %m = phi i32 [ %p, %a ], [ %y, %b ]
      %r = mul i32 %m, 3
      ret i32 %r
    })";
  auto Whole = slice(IR, "r");
  ASSERT_TRUE(Whole.Sliced);
  EXPECT_EQ(count(Whole.Text, "= phi i32"), 1u) << Whole.Text;

  // without room for the link above %join, the phi is an input
  unsigned Saved = config::slicer_max_blocks;
  config::slicer_max_blocks = 3;
  auto Small = slice(IR, "r");
  config::slicer_max_blocks = Saved;
  ASSERT_TRUE(Small.Sliced);
  EXPECT_EQ(signature(Small), "define i32 @cut(i32 %in0) {") << Small.Text;
  EXPECT_EQ(count(Small.Text, "br "), 0u) << Small.Text;
}

TEST(SliceTest, DiamondAboveALoopIsCopiedForItsPhi) {
  // The link with the diamond is copied although the link below it, into
  // the loop, is not: what a link computes stays the same until the root
  // runs.
  auto R = slice(R"(
    declare i1 @g()
    define i32 @f(i32 %x, i32 %y, i1 %c) {
    entry:
      br i1 %c, label %a, label %b
    a:
      %p = add i32 %x, 1
      br label %join
    b:
      %q = shl i32 %y, 2
      br label %join
    join:
      %m = phi i32 [ %p, %a ], [ %q, %b ]
      br label %loop
    loop:
      %i = phi i32 [ 0, %join ], [ %next, %loop ]
      %next = add i32 %i, %m
      %r = xor i32 %next, %m
      %d = call i1 @g()
      br i1 %d, label %loop, label %exit
    exit:
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "= phi i32"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "br i1"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "minotaur-ghost"), 0u) << R.Text;
}

TEST(SliceTest, CopiesSwitches) {
  auto R = slice(R"(
    define i32 @f(i32 %x, i32 %y) {
    entry:
      %a = add i32 %x, %y
      switch i32 %x, label %left [ i32 0, label %right
                                   i32 1, label %out ]
    left:
      br label %join
    right:
      br label %join
    join:
      %p = phi i32 [ %a, %left ], [ %y, %right ]
      %r = sub i32 %p, %y
      ret i32 %r
    out:
      ret i32 0
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "switch i32"), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "label %sink"), 1u) << R.Text;
}

TEST(SliceTest, DropsTheEdgeFromAnUnreachableBlock) {
  auto R = slice(R"(
    define i32 @f(i32 %x, i1 %c) {
    entry:
      br i1 %c, label %a, label %join
    a:
      %p = add i32 %x, 1
      br label %join
    dead:
      br label %join
    join:
      %r = phi i32 [ %p, %a ], [ %x, %entry ], [ 7, %dead ]
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "i32 7"), 0u) << R.Text;
  EXPECT_EQ(count(R.Text, "add i32"), 1u) << R.Text;
}

TEST(SliceTest, PhiOnACycleIsNotCopied) {
  // %one and %two form a cycle with two entries, which is not a loop with
  // a header. A phi in it would need a link that contains the cycle.
  const char *IR = R"(
    declare i1 @c()
    define i64 @f(i64 %i) {
    entry:
      %b = call i1 @c()
      br i1 %b, label %one, label %two
    one:
      %x = phi i64 [ %i, %entry ], [ %y, %two ]
      %p = call i1 @c()
      br i1 %p, label %two, label %end
    two:
      %y = phi i64 [ %i, %entry ], [ %x, %one ]
      %q = call i1 @c()
      br i1 %q, label %one, label %end
    end:
      %f = phi i64 [ %x, %one ], [ %y, %two ]
      %r = add i64 %x, 1
      ret i64 %f
    })";
  EXPECT_FALSE(slice(IR, "x").Sliced);
  EXPECT_FALSE(slice(IR, "f").Sliced);
  // as an operand, the phi is simply an input
  auto R = slice(IR, "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(count(R.Text, "= phi"), 0u) << R.Text;
}

TEST(SliceTest, FreezeIsCopiedOnlyIfNobodyElseSeesIt) {
  // Both users of %fr have to agree on the value it picked.
  auto Shared = slice(R"(
    declare void @use(i32)
    define i32 @f(i32 %x) {
      %fr = freeze i32 %x
      call void @use(i32 %fr)
      %r = and i32 %fr, 1
      ret i32 %r
    })", "r");
  ASSERT_TRUE(Shared.Sliced);
  EXPECT_EQ(count(Shared.Text, "= freeze"), 0u) << Shared.Text;

  // also when the other user is reached through a copied instruction
  auto Indirect = slice(R"(
    declare void @use(i32)
    define i32 @f(i32 %x) {
      %fr = freeze i32 %x
      %a = add i32 %fr, 1
      call void @use(i32 %a)
      %r = and i32 %a, 1
      ret i32 %r
    })", "r");
  ASSERT_TRUE(Indirect.Sliced);
  EXPECT_EQ(count(Indirect.Text, "= freeze"), 0u) << Indirect.Text;

  auto Private = slice(R"(
    define i32 @f(i32 %x) {
      %fr = freeze i32 %x
      %a = add i32 %fr, 1
      %r = and i32 %a, %fr
      ret i32 %r
    })", "r");
  ASSERT_TRUE(Private.Sliced);
  EXPECT_EQ(count(Private.Text, "= freeze"), 1u) << Private.Text;

  // a freeze that is the root is replaced together with all its uses
  EXPECT_EQ(count(slice(R"(
    declare void @use(i32)
    define i32 @f(i32 %x) {
      %r = freeze i32 %x
      call void @use(i32 %r)
      ret i32 %r
    })", "r").Text, "= freeze"), 1u);
}

TEST(SliceTest, HasNoParameterThatNothingReads) {
  // %y is only read by the freeze, which stays outside the slice.
  auto R = slice(R"(
    declare void @use(i32)
    define i32 @f(i32 %x) {
      %y = add i32 %x, 1
      %fr = freeze i32 %y
      call void @use(i32 %fr)
      %r = and i32 %fr, 1
      ret i32 %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(signature(R), "define i32 @cut(i32 noundef %in0) {") << R.Text;
  EXPECT_EQ(count(R.Text, "add i32"), 0u) << R.Text;
}

// Slices `r` in two ways of writing the same code and expects one slice.
void expectSameSlice(const char *One, const char *Other) {
  auto A = slice(One, "r"), B = slice(Other, "r");
  ASSERT_TRUE(A.Sliced);
  ASSERT_TRUE(B.Sliced);
  EXPECT_EQ(A.Text, B.Text);
}

TEST(SliceTest, OperandOrderWithoutMeaningDoesNotChangeTheSlice) {
  // a commutative operation
  expectSameSlice(R"(
    define i32 @f(i32 %x, i32 %y) {
      %a = mul i32 %x, 3
      %r = add i32 %a, %y
      ret i32 %r
    })", R"(
    define i32 @f(i32 %x, i32 %y) {
      %a = mul i32 3, %x
      %r = add i32 %y, %a
      ret i32 %r
    })");
  expectSameSlice(R"(
    define float @f(float %x, float %y) {
      %a = fmul float %x, %y
      %r = fadd float %a, %x
      ret float %r
    })", R"(
    define float @f(float %x, float %y) {
      %a = fmul float %x, %y
      %r = fadd float %x, %a
      ret float %r
    })");
  // the arguments are numbered as they are read, whatever they are called
  expectSameSlice(R"(
    define i32 @f(i32 %x, i32 %y) {
      %r = sub i32 %x, %y
      ret i32 %r
    })", R"(
    define i32 @f(i32 %y, i32 %x) {
      %r = sub i32 %x, %y
      ret i32 %r
    })");
  // a constant on either side
  expectSameSlice(R"(
    define i32 @f(i32 %x) {
      %r = and i32 %x, 7
      ret i32 %r
    })", R"(
    define i32 @f(i32 %x) {
      %r = and i32 7, %x
      ret i32 %r
    })");
  // a commutative intrinsic
  expectSameSlice(R"(
    declare i32 @llvm.smax.i32(i32, i32)
    define i32 @f(i32 %x, i32 %y) {
      %a = shl i32 %x, 1
      %r = call i32 @llvm.smax.i32(i32 %a, i32 %y)
      ret i32 %r
    })", R"(
    declare i32 @llvm.smax.i32(i32, i32)
    define i32 @f(i32 %x, i32 %y) {
      %a = shl i32 %x, 1
      %r = call i32 @llvm.smax.i32(i32 %y, i32 %a)
      ret i32 %r
    })");
}

TEST(SliceTest, ComparisonsAreWrittenOneWay) {
  // a < b is b > a
  expectSameSlice(R"(
    define i1 @f(i32 %x, i32 %y) {
      %r = icmp slt i32 %x, %y
      ret i1 %r
    })", R"(
    define i1 @f(i32 %x, i32 %y) {
      %r = icmp sgt i32 %y, %x
      ret i1 %r
    })");
  expectSameSlice(R"(
    define i1 @f(float %x) {
      %a = fmul float %x, %x
      %r = fcmp ole float %a, 1.0
      ret i1 %r
    })", R"(
    define i1 @f(float %x) {
      %a = fmul float %x, %x
      %r = fcmp oge float 1.0, %a
      ret i1 %r
    })");
  // but a < b is not b < a
  auto A = slice(R"(
    define i1 @f(i32 %x, i32 %y) {
      %a = mul i32 %x, 3
      %r = icmp slt i32 %a, %y
      ret i1 %r
    })", "r");
  auto B = slice(R"(
    define i1 @f(i32 %x, i32 %y) {
      %a = mul i32 %x, 3
      %r = icmp slt i32 %y, %a
      ret i1 %r
    })", "r");
  ASSERT_TRUE(A.Sliced);
  ASSERT_TRUE(B.Sliced);
  EXPECT_NE(A.Text, B.Text);
  EXPECT_EQ(count(B.Text, "icmp sgt i32 %mul0, %in1"), 1u) << B.Text;
}

TEST(SliceTest, EdgesOfAPhiAreListedInTheOrderOfTheirBlocks) {
  expectSameSlice(R"(
    define i32 @f(i32 %x, i32 %y, i1 %c) {
    entry:
      br i1 %c, label %a, label %b
    a:
      br label %join
    b:
      br label %join
    join:
      %r = phi i32 [ %x, %a ], [ %y, %b ]
      ret i32 %r
    })", R"(
    define i32 @f(i32 %x, i32 %y, i1 %c) {
    entry:
      br i1 %c, label %a, label %b
    a:
      br label %join
    b:
      br label %join
    join:
      %r = phi i32 [ %y, %b ], [ %x, %a ]
      ret i32 %r
    })");
}

TEST(SliceTest, BlockOrderOfTheFunctionDoesNotChangeTheSlice) {
  expectSameSlice(R"(
    define i32 @f(i32 %x, i32 %y, i1 %c) {
    entry:
      br i1 %c, label %a, label %b
    a:
      %p = add i32 %x, 1
      br label %join
    b:
      %q = shl i32 %y, 2
      br label %join
    join:
      %r = phi i32 [ %p, %a ], [ %q, %b ]
      ret i32 %r
    })", R"(
    define i32 @f(i32 %x, i32 %y, i1 %c) {
    entry:
      br i1 %c, label %a, label %b
    join:
      %r = phi i32 [ %q, %b ], [ %p, %a ]
      ret i32 %r
    b:
      %q = shl i32 %y, 2
      br label %join
    a:
      %p = add i32 %x, 1
      br label %join
    })");
}

TEST(SliceTest, ParametersCarryWhatIsKnownAboutTheirValues) {
  auto R = slice(R"(
    declare i32 @g()
    declare float @h()
    define i32 @f(i32 noundef %b, i1 %c) {
    entry:
      %t = call i32 @g(), !range !0
      %u = call nofpclass(nan inf) float @h()
      br i1 %c, label %body, label %out
    body:
      %v = fptosi float %u to i32
      %w = select i1 %c, i32 %t, i32 %v
      %r = add i32 %w, %b
      ret i32 %r
    out:
      ret i32 0
    }
    !0 = !{i32 0, i32 10}
    )", "r");
  ASSERT_TRUE(R.Sliced);
  // the branch above the root would have been undefined behaviour on an
  // undefined %c
  EXPECT_EQ(signature(R),
            "define i32 @cut(i1 noundef %in0, float nofpclass(nan inf) %in1, "
            "i32 range(i32 0, 10) %in2, i32 noundef %in3) {") << R.Text;
}

TEST(SliceTest, KeepsTheDenormalEnvironment) {
  auto R = slice(R"(
    define float @f(float %x) denormal_fpenv(preservesign) {
      %r = fadd float %x, 1.0
      ret float %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_NE(R.Text.find("denormal_fpenv(preservesign)"), std::string::npos)
    << R.Text;
}

TEST(SliceTest, NamesSayWhatAValueIsAndAreNeverShared) {
  // Each copied value carries its own number. "log2" ends in a digit, so it
  // is kept apart from its number: without that, the second value would be
  // called %log21, the name the 22nd value would get if it were a "log".
  auto R = slice(R"(
    declare float @llvm.log2.f32(float)
    declare float @llvm.log.f32(float)
    define float @f(float %x, float %y) {
      %a = call float @llvm.log.f32(float %x)
      %b = call float @llvm.log2.f32(float %a)
      %c = fadd float %a, %b
      %r = fadd float %c, %y
      ret float %r
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(signature(R), "define float @cut(float %in0, float %in1) {")
    << R.Text;
  EXPECT_EQ(count(R.Text, "%log0 = "), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "%log2_1 = "), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "%fadd2 = "), 1u) << R.Text;
  EXPECT_EQ(count(R.Text, "%fadd3 = "), 1u) << R.Text;
}

// ---- The contract, checked by running the code ----

void expectContract(const char *IR) {
  LLVMContext Ctx;
  SMDiagnostic Err;
  std::unique_ptr<Module> M = parseAssemblyString(IR, Err, Ctx);
  ASSERT_TRUE(M) << Err.getMessage().str();
  std::string Report;
  raw_string_ostream OS(Report);
  ContractStats Stats;
  for (Function &F : *M)
    Stats += checkSliceContract(F, 300, 7, OS);
  EXPECT_EQ(Stats.violations, 0u) << Report;
  EXPECT_GT(Stats.checks, Stats.inconclusive) << "nothing was compared";
}

TEST(SliceContract, DiamondsAndGhosts) {
  expectContract(R"(
    declare i32 @g()
    define i32 @f(i32 %x, i32 %y) {
    entry:
      %t = call i32 @g()
      %c = icmp slt i32 %x, %y
      br i1 %c, label %a, label %b
    a:
      %p = add i32 %t, %x
      %d = icmp eq i32 %p, 0
      br i1 %d, label %a1, label %join
    a1:
      %u = call i32 @g()
      br label %join
    b:
      %q = call i32 @g()
      %s = mul i32 %q, %y
      br label %join
    join:
      %m = phi i32 [ %p, %a ], [ %u, %a1 ], [ %s, %b ]
      %n = phi i32 [ %x, %a ], [ %p, %a1 ], [ %q, %b ]
      br label %tail
    tail:
      %r = sub i32 %m, %n
      %z = xor i32 %r, %t
      ret i32 %z
    })");
}

TEST(SliceContract, LoopsRecomputeTheirValues) {
  // Every instruction runs many times with different values; a slice has to
  // return the value of the current iteration.
  expectContract(R"(
    declare i32 @g()
    define i32 @f(i32 %x, i32 %n) {
    entry:
      %t = mul i32 %x, 3
      br label %loop
    loop:
      %i = phi i32 [ 0, %entry ], [ %next, %latch ]
      %acc = phi i32 [ %t, %entry ], [ %sum, %latch ]
      %v = call i32 @g()
      %odd = and i32 %v, 1
      %c = icmp eq i32 %odd, 0
      br i1 %c, label %even, label %latch
    even:
      %w = add i32 %v, %t
      br label %latch
    latch:
      %m = phi i32 [ %w, %even ], [ %i, %loop ]
      %sum = add i32 %acc, %m
      %next = add i32 %i, 1
      %lim = and i32 %n, 7
      %done = icmp ugt i32 %next, %lim
      br i1 %done, label %exit, label %loop
    exit:
      %r = sub i32 %sum, %t
      ret i32 %r
    })");
}

TEST(SliceContract, NestedLoopsAndValuesFromInnerLoops) {
  expectContract(R"(
    declare i32 @g()
    define i32 @f(i32 %x, i32 %n) {
    entry:
      br label %outer
    outer:
      %i = phi i32 [ 0, %entry ], [ %i.next, %outer.latch ]
      %a = call i32 @g()
      br label %inner
    inner:
      %j = phi i32 [ 0, %outer ], [ %j.next, %inner ]
      %b = call i32 @g()
      %k = add i32 %b, %a
      %j.next = add i32 %j, 1
      %jc = icmp ult i32 %j.next, 3
      br i1 %jc, label %inner, label %outer.latch
    outer.latch:
      %last = xor i32 %k, %i
      %i.next = add i32 %i, 1
      %lim = and i32 %n, 3
      %ic = icmp ult i32 %i.next, %lim
      br i1 %ic, label %outer, label %exit
    exit:
      %r = add i32 %last, %x
      ret i32 %r
    })");
}

TEST(SliceContract, SwitchesAndIrreducibleCycles) {
  expectContract(R"(
    declare i32 @g()
    define i32 @f(i32 %x, i32 %y) {
    entry:
      %s = and i32 %x, 3
      switch i32 %s, label %d [ i32 0, label %one
                                i32 1, label %two
                                i32 2, label %two ]
    one:
      %p = phi i32 [ %y, %entry ], [ %q1, %two ]
      %p1 = add i32 %p, 1
      %c1 = call i32 @g()
      %b1 = icmp slt i32 %c1, 0
      br i1 %b1, label %two, label %end
    two:
      %q = phi i32 [ %x, %entry ], [ %x, %entry ], [ %p1, %one ]
      %q1 = mul i32 %q, 3
      %c2 = call i32 @g()
      %b2 = icmp slt i32 %c2, 0
      br i1 %b2, label %one, label %end
    d:
      br label %end
    end:
      %r = phi i32 [ %p1, %one ], [ %q1, %two ], [ %s, %d ]
      %z = sub i32 %r, %s
      ret i32 %z
    })");
}

// Replaces instructions by copies of themselves, last one first, so that
// their order in memory no longer follows their order in the function.
// `Keep` leaves that many instructions between two replaced ones.
void reallocate(Function &F, unsigned Keep) {
  std::vector<Instruction *> Old;
  for (Instruction &I : instructions(F))
    if (!I.isTerminator())
      Old.push_back(&I);
  std::vector<Instruction *> Garbage;
  for (unsigned N = Old.size(); N-- > 0;) {
    if (N % (Keep + 1))
      continue;
    Instruction *I = Old[N];
    Instruction *C = I->clone();
    C->insertBefore(I->getIterator());
    C->takeName(I);
    I->replaceAllUsesWith(C);
    I->removeFromParent();
    // freed at the end, so that a copy cannot reuse the same address
    Garbage.push_back(I);
  }
  for (Instruction *I : Garbage)
    I->deleteValue();
}

TEST(SliceTest, SliceDoesNotDependOnAddresses) {
  const char *IR = R"(
    declare i32 @g(i32)
    define i32 @f(i32 %x, i1 %c) {
    entry:
      %p = call i32 @g(i32 1)
      %q = call i32 @g(i32 2)
      br i1 %c, label %left, label %right
    left:
      %s = call i32 @g(i32 3)
      %a = add i32 %s, %p
      br label %join
    right:
      %t = call i32 @g(i32 4)
      %b = mul i32 %q, %t
      br label %join
    join:
      %m = phi i32 [ %a, %left ], [ %b, %right ]
      %u = call i32 @g(i32 5)
      %v = xor i32 %u, %m
      %r = sub i32 %v, %p
      ret i32 %r
    })";
  auto Plain = slice(IR, "r");
  ASSERT_TRUE(Plain.Sliced);
  for (unsigned Keep = 0; Keep < 3; ++Keep) {
    auto Moved = slice(IR, "r", [&](Function &F) { reallocate(F, Keep); });
    ASSERT_TRUE(Moved.Sliced);
    EXPECT_EQ(Plain.Text, Moved.Text) << "Keep = " << Keep;
  }
}

} // namespace
