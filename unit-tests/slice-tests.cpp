// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.

#include "gtest/gtest.h"
#include "config.h"
#include "slice.h"

#include "llvm/Analysis/LoopInfo.h"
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
  LoopInfo LI(DT);

  for (Instruction &I : instructions(*F)) {
    if (I.getName() != Root)
      continue;
    Slice S(*F, LI, DT);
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

TEST(SliceTest, DoesNotFollowPhiWithUnreachableIncomingBlock) {
  auto R = slice(R"(
    define i1 @f(i32 %a) {
    entry:
      %c = icmp sgt i32 %a, 0
      br label %join
    join:
      %r = phi i1 [ %c, %dead ], [ true, %entry ]
      ret i1 %r
    dead:
      br label %join
    })", "r");
  EXPECT_FALSE(R.Sliced);
}

TEST(SliceTest, SkipsIrreducibleCycles) {
  // %one and %two form a cycle with two entries, which LoopInfo does not
  // report as a loop.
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
      ret i64 %f
    })";
  // Following both incoming values of %f would pull the whole cycle in.
  EXPECT_FALSE(slice(IR, "f").Sliced);
  // Inside the cycle the other phi stays an argument, so these are fine.
  EXPECT_TRUE(slice(IR, "x").Sliced);
  EXPECT_TRUE(slice(IR, "y").Sliced);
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

TEST(SliceTest, FollowsConditionsOfCopiedBranches) {
  auto R = slice(BranchOnCompare, "r");
  ASSERT_TRUE(R.Sliced);
  // the branch in the slice tests the compare, not a free argument
  EXPECT_NE(R.Text.find("icmp sgt i32"), std::string::npos) << R.Text;
  std::string Signature = R.Text.substr(0, R.Text.find('\n'));
  EXPECT_EQ(Signature.find("i1 "), std::string::npos) << R.Text;
}

TEST(SliceTest, ConditionsCountAgainstTheDepthLimit) {
  unsigned Saved = config::slicer_max_depth;
  config::slicer_max_depth = 1;
  auto R = slice(BranchOnCompare, "r");
  config::slicer_max_depth = Saved;
  ASSERT_TRUE(R.Sliced);
  EXPECT_EQ(R.Text.find("icmp"), std::string::npos) << R.Text;
}

TEST(SliceTest, FollowsConditionsThroughTheBlocksTheyBringIn) {
  // %c is defined in `entry`, which only joins the slice because the branch
  // in `mid` uses it; the branch in `entry` then brings in %d.
  auto R = slice(R"(
    define i32 @f(i32 %x, i32 %y, i32 %z) {
    entry:
      %c = icmp sgt i32 %y, 7
      %d = icmp ult i32 %z, 5
      br i1 %d, label %mid, label %out
    mid:
      %t = mul i32 %x, 3
      br i1 %c, label %a, label %b
    a:
      %p = add i32 %t, 1
      br label %join
    b:
      br label %join
    join:
      %r = phi i32 [ %p, %a ], [ %t, %b ]
      ret i32 %r
    out:
      ret i32 0
    })", "r");
  ASSERT_TRUE(R.Sliced);
  EXPECT_NE(R.Text.find("icmp sgt i32"), std::string::npos) << R.Text;
  EXPECT_NE(R.Text.find("icmp ult i32"), std::string::npos) << R.Text;
}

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

TEST(SliceTest, SkipsWhenAnInnerBlockEndsInASwitch) {
  EXPECT_FALSE(slice(R"(
    define i32 @f(i32 %x, i32 %y) {
    entry:
      %a = add i32 %x, %y
      switch i32 %x, label %left [ i32 0, label %right ]
    left:
      br label %join
    right:
      br label %join
    join:
      %p = phi i32 [ %a, %left ], [ %y, %right ]
      %r = sub i32 %p, %y
      ret i32 %r
    })", "r").Sliced);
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
