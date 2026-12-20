// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.
#include "slice.h"
#include "slice-check.h"
#include "config.h"

#include "llvm/IR/Verifier.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/PrettyStackTrace.h"
#include "llvm/Support/Signals.h"
#include "llvm/Support/SourceMgr.h"

using namespace std;
using namespace llvm;
using namespace minotaur;

static cl::OptionCategory minotaur_slice("slice-ir options");

static cl::opt<string> opt_file(cl::Positional, cl::desc("bitcode_file"),
  cl::Required, cl::value_desc("filename"),
  cl::cat(minotaur_slice));

static cl::opt<bool> dump_files("dump-files",
  llvm::cl::desc("if enabled, dump the sliced bitcode to files"),
  llvm::cl::init(false), llvm::cl::cat(minotaur_slice));

static cl::opt<unsigned> check_runs("check",
  llvm::cl::desc("run every function this many times on random inputs and "
                 "check that each slice returns the value of its root"),
  llvm::cl::init(0), llvm::cl::cat(minotaur_slice));

static cl::opt<string> opt_root("root",
  llvm::cl::desc("only slice the instructions with this name"),
  llvm::cl::value_desc("name"), llvm::cl::cat(minotaur_slice));

static llvm::ExitOnError ExitOnErr;

// adapted from llvm-dis.cpp
static std::unique_ptr<Module> openInputFile(LLVMContext &Context,
                                             string InputFilename) {
  auto MB = ExitOnErr(errorOrToExpected(MemoryBuffer::getFile(InputFilename)));
  llvm::SMDiagnostic Diag;
  auto M = getLazyIRModule(std::move(MB), Diag, Context,
                           /*ShouldLazyLoadMetadata=*/true);
  if (!M) {
    Diag.print("", llvm::errs(), false);
    return 0;
  }
  ExitOnErr(M->materializeAll());
  return M;
}

int main(int argc, char **argv) {
  llvm::sys::PrintStackTraceOnErrorSignal(argv[0]);
  llvm::PrettyStackTraceProgram X(argc, argv);
  llvm::EnableDebugBuffering = true;
  llvm::LLVMContext Context;

  llvm::cl::ParseCommandLineOptions(argc, argv, "Minotaur Program Slicer\n");

  auto M = openInputFile(Context, opt_file);
  if (!M)
    return 1;
  // the slicer is only ever given valid IR
  if (llvm::verifyModule(*M, &llvm::errs()))
    return 1;

  if (check_runs) {
    ContractStats stats;
    for (auto &F : *M)
      stats += checkSliceContract(F, check_runs, 1, llvm::errs());
    llvm::outs() << "slices=" << stats.slices << " checks=" << stats.checks
                 << " inconclusive=" << stats.inconclusive
                 << " violations=" << stats.violations << "\n";
    return stats.violations ? 2 : 0;
  }

  // the slicer reports what it does on the debug stream
  config::debug_slicer = true;
  config::set_debug(llvm::outs());

  for (auto &F : *M) {
    if (F.isDeclaration())
      continue;

    llvm::PassBuilder PB(Context);
    llvm::FunctionAnalysisManager FAM;
    PB.registerFunctionAnalyses(FAM);

    DominatorTree &DT = FAM.getResult<DominatorTreeAnalysis>(F);

    unsigned count = 0;
    for (auto &BB : F) {
      for (auto &I : BB) {
        if (I.getType()->isVoidTy())
          continue;
        if (!opt_root.empty() && I.getName() != opt_root)
          continue;
        Slice S(F, DT);
        if (!S.extractExpr(I).has_value())
          continue;
        if (!dump_files)
          continue;
        std::error_code EC;
        string filename = "slice_" + string(F.getName()) +
                          "_" + to_string(count++) + ".ll";
        llvm::raw_fd_ostream OS(filename, EC, sys::fs::OpenFlags::OF_None);
        if (EC)
          continue;
        S.getNewModule()->print(OS, nullptr);
      }
    }
  }

  return 0;
}
