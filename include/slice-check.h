// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.
#pragma once

#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdint>

namespace minotaur {

struct ContractStats {
  unsigned slices = 0;       // instructions that have a slice
  unsigned checks = 0;       // times a slice was compared with its root
  unsigned inconclusive = 0; // times a value could not be computed
  unsigned violations = 0;

  ContractStats& operator+=(const ContractStats &other) {
    slices += other.slices;
    checks += other.checks;
    inconclusive += other.inconclusive;
    violations += other.violations;
    return *this;
  }
};

// Tests the contract of the slicer on `F` by running it.
//
// The function is executed `runs` times on random arguments. Instructions
// that are not a function of their operands (loads, calls, ...) produce a
// fresh random value every time they run. Each time an instruction has run,
// its slice is evaluated on the values its inputs have at that moment and
// has to return the value the instruction just produced.
//
// Each slice is also checked for its shape: a ghost input is exactly an
// input that does not dominate the root, and everything else a rewrite may
// read exists where the root is.
//
// Violations are described on `os`.
ContractStats checkSliceContract(llvm::Function &F, unsigned runs,
                                 uint64_t seed, llvm::raw_ostream &os);

} // namespace minotaur
