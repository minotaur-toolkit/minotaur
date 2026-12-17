// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.

#include "gtest/gtest.h"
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

#include <memory>
#include <string>

using namespace llvm;
using namespace minotaur;

namespace {

struct SliceResult {
  bool Sliced = false;
  std::string Text;
};

// Slices the instruction called `Root` in the function `f` of `IR`.
SliceResult slice(const char *IR, const char *Root) {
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

} // namespace
