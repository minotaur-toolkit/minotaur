// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.
#pragma once

#include "llvm/Support/raw_ostream.h"

namespace minotaur {
namespace config {

extern bool disable_poison_input;
extern bool disable_undef_input;
extern bool debug_slicer;
extern bool debug_enumerator;
extern bool debug_tv;
extern bool debug_codegen;
extern bool debug_parser;
extern bool ignore_machine_cost;
extern bool smt_verbose;
extern bool disable_avx512;
extern bool show_stats;
extern bool enable_depth2;
extern bool enable_depth3;

extern unsigned slice_to;
extern unsigned slicer_max_depth;
extern unsigned slicer_max_blocks;
extern unsigned slicer_max_guards;

llvm::raw_ostream &dbg();
void set_debug(llvm::raw_ostream &os);

extern const char minotaur_version[];

// Conditional debug stream. Usage:
//   DebugStream<&config::debug_codegen>() << "msg";
template<bool *Flag>
struct DebugStream {
  template<class T>
  DebugStream &operator<<(const T &s) {
    if (*Flag)
      dbg() << s;
    return *this;
  }
};

} // namespace config
} // namespace minotaur
