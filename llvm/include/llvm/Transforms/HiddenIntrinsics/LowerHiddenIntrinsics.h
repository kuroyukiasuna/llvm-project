#ifndef LLVM_LOWER_HIDDEN_INTRINSICS_H
#define LLVM_LOWER_HIDDEN_INTRINSICS_H

#include "llvm/IR/PassManager.h"

namespace llvm {

class Function;

struct LowerHiddenIntrinsicsPass
    : public RequiredPassInfoMixin<LowerHiddenIntrinsicsPass> {
  PreservedAnalyses run(Function &F, FunctionAnalysisManager &FAM);
};

} // end namespace llvm

#endif // LLVM_LOWER_HIDDEN_INTRINSICS_H
