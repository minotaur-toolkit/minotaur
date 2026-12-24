// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.
#include "config.h"
#include "enumerator.h"
#include "codegen.h"
#include "slice.h"
#include "utils.h"
#include "parse.h"

#include "util/random.h"
#include "llvm_util/llvm2alive.h"
#include "smt/smt.h"
#include "tools/transform.h"
#include "util/compiler.h"
#include "util/config.h"

#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/MemoryDependenceAnalysis.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/Pass.h"
#include "llvm/Passes/PassBuilder.h"
#if __has_include("llvm/Plugins/PassPlugin.h")
#include "llvm/Plugins/PassPlugin.h"
#else
#include "llvm/Passes/PassPlugin.h"
#endif
#include "llvm/Support/Casting.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include "hiredis.h"

#include <filesystem>
#include <iostream>
#include <unordered_map>

using namespace std;
using namespace llvm;
using namespace minotaur;

namespace fs = std::filesystem;

namespace {

llvm::cl::opt<unsigned> smt_to(
    "minotaur-query-to",
    llvm::cl::desc("minotaur: timeout for SMT queries"),
    llvm::cl::init(180), llvm::cl::value_desc("s"));

llvm::cl::opt<unsigned> slice_to(
    "minotaur-slice-to",
    llvm::cl::desc("minotaur: timeout per slice"),
    llvm::cl::init(900), llvm::cl::value_desc("s"));

llvm::cl::opt<string> cvc5_path(
    "minotaur-cvc5",
    llvm::cl::desc("minotaur: a cvc5 binary to ask when Z3 gives up on a "
                   "query"),
    llvm::cl::value_desc("path"));

llvm::cl::opt<bool> cvc5_first(
    "minotaur-cvc5-first",
    llvm::cl::desc("minotaur: ask cvc5 before Z3, not after"),
    llvm::cl::init(false));

llvm::cl::opt<bool> smt_verbose(
    "minotaur-smt-verbose",
    llvm::cl::desc("minotaur: SMT verbose mode"),
    llvm::cl::init(false));

llvm::cl::opt<bool> enable_caching(
    "minotaur-enable-caching",
    llvm::cl::desc("minotaur: enable result caching"),
    llvm::cl::init(true));

llvm::cl::opt<bool> ignore_mca(
    "minotaur-ignore-machine-cost",
    llvm::cl::desc("minotaur: ignore llvm-mca cost model"),
    llvm::cl::init(false));

llvm::cl::opt<bool> debug_enumerator(
    "minotaur-debug-enumerator",
    llvm::cl::desc("minotaur: enable enumerator debug output"),
    llvm::cl::init(false));

llvm::cl::opt<bool> debug_slicer(
    "minotaur-debug-slicer",
    llvm::cl::desc("minotaur: enable slicer debug output"),
    llvm::cl::init(false));

llvm::cl::opt<bool> debug_tv(
    "minotaur-debug-tv",
    llvm::cl::desc("minotaur: enable alive2 debug output"),
    llvm::cl::init(false));

llvm::cl::opt<bool> debug_codegen(
    "minotaur-debug-codegen",
    llvm::cl::desc("minotaur: enable codegen debug output"),
    llvm::cl::init(false));

llvm::cl::opt<bool> debug_parser(
    "minotaur-debug-parser",
    llvm::cl::desc("minotaur: enable parser debug output"),
    llvm::cl::init(false));

llvm::cl::opt<unsigned> redis_port(
    "minotaur-redis-port",
    llvm::cl::desc("redis port number"),
    llvm::cl::init(6379));

llvm::cl::opt<std::string> redis_socket(
    "minotaur-redis-socket",
    llvm::cl::desc("Redis UNIX socket (overrides the TCP port)"),
    llvm::cl::init(""));

llvm::cl::opt<bool> no_infer(
    "minotaur-no-infer",
    llvm::cl::desc("minotaur: do not run synthesizer"),
    llvm::cl::init(false));

llvm::cl::opt<bool> no_slice(
    "minotaur-no-slice",
    llvm::cl::desc("minotaur: do not run slicer"),
    llvm::cl::init(false));

llvm::cl::opt<bool> force_infer(
    "minotaur-force-infer",
    llvm::cl::desc("minotaur: force infer even if cache hits"),
    llvm::cl::init(false));

llvm::cl::opt<string> report_dir("minotaur-report-dir",
  llvm::cl::desc("Save report to disk"), llvm::cl::value_desc("directory"));

llvm::cl::opt<bool> enable_depth2(
    "minotaur-enable-depth2",
    llvm::cl::desc("minotaur: enable depth-2 enumeration"),
    llvm::cl::init(false));

llvm::cl::opt<bool> enable_depth3(
    "minotaur-enable-depth3",
    llvm::cl::desc("minotaur: enable depth-3 enumeration"),
    llvm::cl::init(false));

// The replacement has to exist at the use it takes over. It is either a new
// instruction right behind the root, or a value the slice already had.
static bool dom_check(llvm::Value *V, DominatorTree &DT, llvm::Use &U) {
  auto *I = dyn_cast<Instruction>(V);
  return !I || DT.dominates(I, U);
}

// True if nothing observable depends on the value of I: every chain of users
// ends in instructions that could be deleted. This is the case for the
// operands of an instruction that has just been replaced, which stay in the
// function until the final clean-up.
static bool value_is_unused(Instruction &I) {
  SmallPtrSet<Instruction *, 16> Seen;
  SmallVector<Instruction *, 16> Worklist;
  Seen.insert(&I);
  Worklist.push_back(&I);
  while (!Worklist.empty()) {
    Instruction *Cur = Worklist.pop_back_val();
    for (User *U : Cur->users()) {
      auto *UI = dyn_cast<Instruction>(U);
      if (!UI || UI->isTerminator() || UI->getType()->isVoidTy() ||
          UI->mayHaveSideEffects())
        return false;
      if (Seen.insert(UI).second)
        Worklist.push_back(UI);
    }
  }
  return true;
}

struct debug {
  template<class T>
  debug &operator<<(const T &s) {
    if (debug_enumerator || debug_slicer ||
        debug_tv || debug_codegen)
      minotaur::config::dbg() << s;
    return *this;
  }
};

static optional<Rewrite>
infer(Function &F, Instruction *I, redisContext *ctx, Enumerator &EN,
      parse::Parser &P, const CacheProvenance &Provenance) {
  string bytecode;
  llvm::raw_string_ostream bs(bytecode);
  // Parsing a cached cut from a worker's temporary file changes its module ID
  // and default source filename. Keep those paths out of the cache key;
  // source provenance is stored separately in the Redis entry.
  auto CacheModule = CloneModule(*F.getParent());
  CacheModule->setModuleIdentifier("");
  CacheModule->setSourceFileName("");
  CacheModule->print(bs, nullptr);
  bs.flush();

  vector<Rewrite> RHSs;

  bool from_cache = false;

  // for caching, minotaur has three modes:
  // 1. no_infer: do not run synthesizer
  // 2. force_infer: force synthesizer even if cache hits
  // 3. normal mode: run synthesizer if cache miss

  // check cache only in normal mode
  if (enable_caching && ctx && !force_infer && !no_infer) {
    std::string rewrite;

    if (minotaur::hGet(bytecode.c_str(), bytecode.size(), rewrite, ctx)) {
      if (rewrite == "<no-sol>" || rewrite == "<timeout>") {
        debug() << "[online] cache matched, but no solution found in "
                    "previous run, skipping function: "
                << F.getName() << "\n";
        return nullopt;
      } else {
        debug() << "[online] cache matched, using previous solution for "
                    "function: "
                << F.getName() << "\n";
        RHSs = P.parse(F, rewrite);
        if (RHSs.empty()) {
          debug() << "[online] failed to parse cached solution\n";
          return nullopt;
        }
        debug() << *RHSs[0].I << "\n";
        from_cache = true;
      }
    }
  }


  if (no_infer) {
  // Queue new cuts without replacing already processed cache entries.
    if (enable_caching && ctx) {
      hSetPending(bytecode.c_str(), bytecode.size(), ctx, Provenance);
    }
    debug() << "[online] skipping synthesizer\n";
    return nullopt;
  } else if (!from_cache) {
    // in force_infer mode, as from_cache is always false, we run synthesizer
    // in normal mode, we run synthesizer only when cache misses
    debug() << "[online] working on function:\n" << F;
    RHSs = EN.solve(F, I);
    if (RHSs.empty()) {
      if (enable_caching && ctx)
        hSetNoSolution(bytecode.c_str(), bytecode.size(), ctx, Provenance);
      return nullopt;
    }
  }

  auto R = RHSs[0];
  debug() << "[online] synthesized solution:\n" << *R.I << "\n";

  // write back to cache
  if (!from_cache && enable_caching && ctx) {
    debug()<<"[online] caching solution\n";
    string rewrite;
    raw_string_ostream rs(rewrite);
    R.I->print(rs);
    rs.flush();
    hSetRewrite(bytecode.c_str(), bytecode.size(),
                "", 0,
                rewrite, ctx, R.CostAfter, R.CostBefore, Provenance);
  }
  return R;
}

static bool
optimize_function(llvm::Function &F, LoopInfo &LI, DominatorTree &DT,
                  TargetLibraryInfoWrapperPass &TLI) {
  // set up debug output
  std::unique_ptr<raw_fd_ostream> owned_out_file;
  raw_ostream *out_file = &errs();
  if (!report_dir.empty()) {
    {
      std::error_code ec;
      fs::create_directories(report_dir.getValue(), ec);
      if (ec) {
        cerr << "Alive2: Couldn't create report directory!" << endl;
        exit(1);
      }
    }

    fs::path fname = "minotaur.txt";
    fs::path path = fs::path(report_dir.getValue()) / fname.filename();

    do {
      auto newname = fname.stem();
      if (newname.compare("-") == 0 || newname.compare("<stdin>") == 0)
        newname = "in";
      newname += "_" + util::get_random_str(8) + ".txt";
      path.replace_filename(newname);
    } while (fs::exists(path));

    std::error_code EC;
    owned_out_file =
        std::make_unique<raw_fd_ostream>(path.string(), EC, llvm::sys::fs::OF_None);

    if (EC) {
      cerr << "Alive2: Couldn't open report file!" << endl;
      exit(1);
    }
    out_file = owned_out_file.get();
  }
  config::set_debug(*out_file);

  debug() << "[online] minotaur version " << config::minotaur_version << " "
          << "working on source: " << F.getParent()->getSourceFileName() << "\n";

  debug() << "[online] working on function: " << F.getName() << "\n";
  debug() << *F.getParent() << "\n";

  // set alive2 options
  config::ignore_machine_cost = ignore_mca;
  config::debug_enumerator = debug_enumerator;
  config::debug_tv = debug_tv;
  config::debug_slicer = debug_slicer;
  config::debug_codegen = debug_codegen;
  config::debug_parser = debug_parser;
  config::slice_to = slice_to;
  config::enable_depth2 = enable_depth2;
  config::enable_depth3 = enable_depth3;
  smt::solver_print_queries(smt_verbose);

  smt::set_query_timeout(to_string(smt_to * 1000));
  smt::set_cvc5(cvc5_path, cvc5_first);

  redisContext *ctx = nullptr;
  bool caching = enable_caching;
  if (caching) {
    ctx = redis_socket.empty() ? redisConnect("127.0.0.1", redis_port)
                              : redisConnectUnix(redis_socket.c_str());
    if (!ctx || ctx->err) {
      debug() << "[online] redis connection failed"
              << (ctx ? (string(": ") + ctx->errstr) : "") << "\n";
      if (ctx) redisFree(ctx);
      ctx = nullptr;
      caching = false;
    }
  }

  bool changed = false;

  if (no_slice) {
    // in this mode we assume only one return point, we do not run slicer,
    // we check if return value can be optimized

    ValueToValueMapTy vv;
    auto newM = CloneModule(*F.getParent(), vv);
    debug() << *newM;

    auto newF = cast<Function>(vv[&F]);

    ReturnInst *ret = nullptr;
    for (auto &BB : *newF) {
      for (auto &I : BB) {
        if (isa<ReturnInst>(I)) {
          ret = cast<ReturnInst>(&I);
          break;
        }
      }
      if (ret)
        break;
    }

    Instruction *retI = ret ? dyn_cast<Instruction>(ret->getReturnValue())
                            : nullptr;
    if (!ret) {
      debug() << "[online] no return instruction found, skipping\n";
    } else if (!retI) {
      debug() << "[online] return value is not an instruction, skipping\n";
    } else {
      Enumerator EN;
      parse::Parser P(*newF);
      CacheProvenance Provenance{F.getName(),
                                 F.getParent()->getSourceFileName()};
      auto R = infer(*newF, retI, ctx, EN, P, Provenance);
      if (R.has_value()) {
        unordered_set<llvm::Function*> IntrinDecls;
        ValueToValueMapTy vmap;
        // Inference uses the clone; emit the verified rewrite in the original
        // function, where its arguments and existing instructions belong.
        for (auto Entry : vv) {
          if (Entry.second)
            vmap[Entry.second] = const_cast<llvm::Value*>(Entry.first);
        }
        auto *OriginalI = cast<Instruction>(vmap[retI]);
        auto *V = LLVMGen(OriginalI, IntrinDecls).codeGen(R->I, vmap);
        V = llvm::IRBuilder<>(OriginalI).CreateBitCast(V, OriginalI->getType());
        OriginalI->replaceAllUsesWith(V);
        changed = true;
      }
    }
  } else {
    for (auto &BB : F) {
      SmallVector<Instruction *, 32> WorkList;
      for (auto &I : BB) {
        if (!I.getType()->isVoidTy())
          WorkList.push_back(&I);
      }

      // Visit users before defs so cross-width folds such as
      // fptrunc(fmax(fpext x, fpext y)) can be attempted at the trunc root
      // before earlier producer slices burn the entire slice budget.
      for (auto It = WorkList.rbegin(); It != WorkList.rend(); ++It) {
        auto &I = **It;

        // A rewrite of a user leaves its operands dead; do not spend the
        // slice budget on values nobody reads.
        if (value_is_unused(I)) {
          debug() << "[online] value is unused, skipping:" << I << "\n";
          continue;
        }

        minotaur::Slice S(F, DT);
        auto NewF = S.extractExpr(I);
        if (!NewF.has_value())
          continue;

        Enumerator EN;
        parse::Parser P(NewF->first);
        CacheProvenance Provenance{F.getName(),
                                   F.getParent()->getSourceFileName()};
        auto R = infer(NewF->first, NewF->second, ctx, EN, P, Provenance);

        if (!R.has_value())
          continue;

        unordered_set<llvm::Function*> IntrinDecls;
        Instruction *insertpt = I.getNextNode();
        while(isa<PHINode>(insertpt)) {
          insertpt = insertpt->getNextNode();
        }

        auto *V = LLVMGen(insertpt, IntrinDecls).codeGen(R->I, S.getValueMap());
        V = llvm::IRBuilder<>(insertpt).CreateBitCast(V, I.getType());

        I.replaceUsesWithIf(V, [&changed, &V, &DT](Use &U) {
          if(dom_check(V, DT, U)) {
            changed = true;
            return true;
          }
          return false;
        });
      }
    }
  }

  if (changed) {
    F.removeFnAttr("min-legal-vector-width");
    eliminate_dead_code(F);
  }

  if (caching && ctx) {
    redisFree(ctx);
  }

  if (changed)
    debug() << "[online] minotaur completed, changed the program\n";
  else {
    debug() << "[online] minotaur completed, no change to the program\n";
  }

  if (owned_out_file) {
    owned_out_file->flush();
  }

  return changed;
}

struct SuperoptimizerLegacyPass final : public llvm::FunctionPass {
  static char ID;

  SuperoptimizerLegacyPass() : FunctionPass(ID) {}

  bool runOnFunction(llvm::Function &F) override {
    LoopInfo &LI =
      getAnalysis<LoopInfoWrapperPass>().getLoopInfo();
    DominatorTree &DT =
      getAnalysis<DominatorTreeWrapperPass>().getDomTree();
    TargetLibraryInfoWrapperPass TLI(Triple(F.getParent()->getTargetTriple()));

    return optimize_function(F, LI, DT, TLI);
  }

  bool doInitialization(llvm::Module &module) override {
    return false;
  }

  bool doFinalization(llvm::Module &) override {
    return false;
  }

  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.addRequired<TargetLibraryInfoWrapperPass>();
    AU.addRequired<LoopInfoWrapperPass>();
    AU.addRequired<DominatorTreeWrapperPass>();
    AU.addRequired<MemoryDependenceWrapperPass>();
    AU.setPreservesAll();
  }
};

char SuperoptimizerLegacyPass::ID = 0;
} // namespace

namespace llvm {
RegisterPass<SuperoptimizerLegacyPass> X("so", "Superoptimizer", false, false);
}

namespace {

struct SuperoptimizerPass : OptionalPassInfoMixin<SuperoptimizerPass> {
  PreservedAnalyses run(llvm::Function &F, FunctionAnalysisManager &FAM) {
    //TargetLibraryInfo &TLI = FAM.getResult<TargetLibraryAnalysis>(F);
    PreservedAnalyses PA;
    PA.preserveSet<CFGAnalyses>();

    if (F.isDeclaration())
      return PA;

    LoopInfo &LI = FAM.getResult<llvm::LoopAnalysis>(F);
    DominatorTree &DT = FAM.getResult<DominatorTreeAnalysis>(F);
    TargetLibraryInfoWrapperPass TLI(Triple(F.getParent()->getTargetTriple()));
    optimize_function(F, LI, DT, TLI);
    return PA;
  }
};

}// namespace

bool pipelineParsingCallback(StringRef Name, FunctionPassManager &FPM,
                             ArrayRef<PassBuilder::PipelineElement>) {
  if (Name == "minotaur") {
    FPM.addPass(SuperoptimizerPass());
    return true;
  }
  return false;
}

void passBuilderCallback(PassBuilder &PB) {
  PB.registerPipelineParsingCallback(pipelineParsingCallback);
  PB.registerVectorizerEndEPCallback(
      [](llvm::FunctionPassManager &FPM, llvm::OptimizationLevel) {
        FPM.addPass(SuperoptimizerPass());
      });
}

PassPluginLibraryInfo getMinotaurPassInfo() {
  llvm::PassPluginLibraryInfo PPLI;

  PPLI.APIVersion = LLVM_PLUGIN_API_VERSION;
  PPLI.PluginName = "MinotaurPass";
  PPLI.PluginVersion = LLVM_VERSION_STRING;
  PPLI.RegisterPassBuilderCallbacks = passBuilderCallback;

  return PPLI;
}

extern "C" LLVM_ATTRIBUTE_WEAK PassPluginLibraryInfo llvmGetPassPluginInfo() {
  return getMinotaurPassInfo();
}
