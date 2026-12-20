// Copyright (c) 2020-present, author: Zhengyang Liu (liuz@cs.utah.edu).
// Distributed under the MIT license that can be found in the LICENSE file.
#pragma once

#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Value.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include <functional>
#include <memory>
#include <optional>

namespace minotaur {

// Cuts the computation of one value out of a function, as a function of
// its own that a rewrite can be searched for. lib/slice.cpp describes what
// a slice contains and why replacing the value by it is sound.
class Slice {
  llvm::Function &f;
  llvm::DominatorTree &DT;

  std::unique_ptr<llvm::Module> m;
  llvm::ValueToValueMapTy mapping;

public:
  Slice(llvm::Function &f, llvm::DominatorTree &DT) : f(f), DT(DT) {}

  // A ghost input is a parameter of a slice whose value does not exist where
  // the root is. The slice reads it; a rewrite of the root must not.
  static constexpr const char *GhostAttribute = "minotaur-ghost";
  static bool isGhostInput(const llvm::Argument &arg) {
    return arg.hasAttribute(GhostAttribute);
  }

  std::unique_ptr<llvm::Module> getNewModule() { return std::move(m); }
  llvm::ValueToValueMapTy& getValueMap() { return mapping; }
  std::optional<std::pair<std::reference_wrapper<llvm::Function>,
    llvm::Instruction*>> extractExpr(llvm::Value&);
};

} // namespace minotaur