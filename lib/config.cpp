// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.
#include "config.h"
#include "minotaur_gen.h"
#include "llvm/Support/raw_ostream.h"



static llvm::raw_ostream *debug_os = &llvm::nulls();

namespace minotaur {
namespace config {

bool disable_poison_input = false;
bool disable_undef_input = true;
bool debug_slicer = false;
bool debug_enumerator = false;
bool debug_tv = false;
bool debug_codegen = false;
bool debug_parser = false;
bool ignore_machine_cost = false;
bool smt_verbose = false;
bool disable_avx512 = true;
bool show_stats = false;
bool enable_depth2 = false;
bool enable_depth3 = false;

unsigned slice_to = 900;
unsigned slicer_max_depth = 5;
unsigned slicer_max_blocks = 20;
unsigned slicer_max_guards = 4;


llvm::raw_ostream &dbg() {
  return *debug_os;
}

void set_debug(llvm::raw_ostream &os) {
  debug_os = &os;
}

const char minotaur_version[] = {
  MINOTAUR_VERSION
};

} // namespace config
} // namespace minotaur
