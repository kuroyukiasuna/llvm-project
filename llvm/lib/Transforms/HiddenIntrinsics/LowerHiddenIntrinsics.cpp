#include "llvm/Transforms/HiddenIntrinsics/LowerHiddenIntrinsics.h"
#include "llvm/Config/llvm-config.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InlineAsm.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Plugins/PassPlugin.h"

using namespace llvm;

[[maybe_unused]] static bool
emitTLSKeyRetrieval(SmallVector<CallInst *, 8> &ToReplace,
                    FunctionCallee &ReadKey) {
  bool Changed = false;
  for (CallInst *CI : ToReplace) {
    IRBuilder<> B(CI);
    auto ID = CI->getCalledFunction()->getIntrinsicID();

    if (ID == Intrinsic::hidden_load) {
      // %enc   = load i32, ptr %p
      // %key64 = call i64 @__hidden_read_key()
      // %key   = trunc i64 %key64 to i32
      // %val   = xor i32 %enc, %key
      Type *ValTy = CI->getType();

      Value *Ptr = CI->getArgOperand(0);
      Value *Enc =
          B.CreateAlignedLoad(ValTy, Ptr, CI->getParamAlign(0), "hidden.enc");
      Value *Key64 = B.CreateCall(ReadKey, {}, "hidden.key64");
      Value *Key = B.CreateTrunc(Key64, ValTy, "hidden.key");
      Value *Val = B.CreateXor(Enc, Key, "hidden.val");

      CI->replaceAllUsesWith(Val);
    } else { // hidden_store
      // %key64 = call i64 @__hidden_read_key()
      // %key   = trunc i64 %key64 to i32
      // %enc   = xor i32 %val, %key
      //          store i32 %enc, ptr %p
      Value *Val = CI->getArgOperand(0);
      Value *Ptr = CI->getArgOperand(1);
      Type *ValTy = Val->getType();

      Value *Key64 = B.CreateCall(ReadKey, {}, "hidden.key64");
      Value *Key = B.CreateTrunc(Key64, ValTy, "hidden.key");
      Value *Enc = B.CreateXor(Val, Key, "hidden.enc");
      B.CreateAlignedStore(Enc, Ptr, CI->getParamAlign(1));
    }

    CI->eraseFromParent();
    Changed = true;
  }
  return Changed;
}

static Value *emitPACGAInlineAsm(IRBuilder<> &B, Value *Input,
                                 Value *Modifier) {
  // inline asm: pacga %0, %1, %2
  FunctionType *AsmTy = FunctionType::get(
      B.getInt64Ty(), {B.getInt64Ty(), B.getInt64Ty()}, false);

  InlineAsm *PacGA =
      InlineAsm::get(AsmTy,
                     "pacga $0, $1, $2", // asm string
                     "=r,r,r", // constraints: output reg, two input regs
                     /*hasSideEffects=*/false);

  return B.CreateCall(PacGA, {Input, Modifier}, "hidden.ks64");
}

[[maybe_unused]] static bool
emitPACGAInline(SmallVector<CallInst *, 8> &ToReplace) {
  bool Changed = false;
  for (CallInst *CI : ToReplace) {
    IRBuilder<> B(CI);
    auto ID = CI->getCalledFunction()->getIntrinsicID();

    if (ID == Intrinsic::hidden_load) {
      /*
      %hidden.enc     = load i32, ptr %field_ptr, align 4

      ; Derive keystream from field address using PACGA
      ; PACGA(0, field_ptr_as_int) — key never leaves hardware
      %hidden.addr    = ptrtoint ptr %field_ptr to i64
      %hidden.ks64    = call i64 @llvm.aarch64.pacga(i64 0, i64 %hidden.addr)
      %hidden.ks32    = trunc i64 %hidden.ks64 to i32

      ; Decrypt
      %hidden.val     = xor i32 %hidden.enc, %hidden.ks32

      ; %hidden.val is the plaintext — used by subsequent instructions
      */
      Type *ValTy = CI->getType();
      Value *Ptr = CI->getArgOperand(0);
      Value *Enc =
          B.CreateAlignedLoad(ValTy, Ptr, CI->getParamAlign(0), "hidden.enc");
      Value *Addr = B.CreatePtrToInt(Ptr, B.getInt64Ty(), "hidden.addr");
      Value *Zero = ConstantInt::get(B.getInt64Ty(), 0);
      Value *KS64 = emitPACGAInlineAsm(B, Zero, Addr);
      Value *Shifted = B.CreateLShr(KS64, ConstantInt::get(B.getInt64Ty(), 32),
                                    "hidden.ks64.hi");
      Value *KS = B.CreateTrunc(Shifted, ValTy, "hidden.ks");
      Value *Val = B.CreateXor(Enc, KS, "hidden.val");

      CI->replaceAllUsesWith(Val);
    } else { // hidden_store
      /*
      ; Derive keystream from same field address
      %hidden.addr    = ptrtoint ptr %field_ptr to i64
      %hidden.ks64    = call i64 @llvm.aarch64.pacga(i64 0, i64 %hidden.addr)
      %hidden.ks32    = trunc i64 %hidden.ks64 to i32

      ; Encrypt
      %hidden.enc     = xor i32 %val, %hidden.ks32

      ; Store encrypted value
      store i32 %hidden.enc, ptr %field_ptr, align 4
      */
      Value *Val = CI->getArgOperand(0);
      Value *Ptr = CI->getArgOperand(1);
      Type *ValTy = Val->getType();

      Value *Addr = B.CreatePtrToInt(Ptr, B.getInt64Ty(), "hidden.addr");
      Value *Zero = ConstantInt::get(B.getInt64Ty(), 0);
      Value *KS64 = emitPACGAInlineAsm(B, Zero, Addr);
      Value *Shifted = B.CreateLShr(KS64, ConstantInt::get(B.getInt64Ty(), 32),
                                    "hidden.ks64.hi");
      Value *KS = B.CreateTrunc(Shifted, ValTy, "hidden.ks");
      Value *Enc = B.CreateXor(Val, KS, "hidden.enc");
      B.CreateAlignedStore(Enc, Ptr, CI->getParamAlign(1));
    }

    CI->eraseFromParent();
    Changed = true;
  }
  return Changed;
}

static bool lowerHiddenIntrinsics(Function &F, FunctionAnalysisManager &FAM) {
  Module *M = F.getParent();

  SmallVector<CallInst *, 8> ToReplace;
  for (auto &BB : F)
    for (auto &I : BB)
      if (auto *CI = dyn_cast<CallInst>(&I))
        if (CI->getIntrinsicID() == Intrinsic::hidden_load ||
            CI->getIntrinsicID() == Intrinsic::hidden_store)
          ToReplace.push_back(CI);
  if (ToReplace.empty())
    return false;

#if defined(__aarch64__) && defined(USE_PACGA)
  return emitPACGAInline(ToReplace);
#else
  FunctionCallee ReadKey = M->getOrInsertFunction(
      "__hidden_read_key",
      FunctionType::get(Type::getInt64Ty(M->getContext()), false));
  return emitTLSKeyRetrieval(ToReplace, ReadKey);
#endif
}

PreservedAnalyses LowerHiddenIntrinsicsPass::run(Function &F,
                                                 FunctionAnalysisManager &FAM) {
  if (lowerHiddenIntrinsics(F, FAM)) {
    return PreservedAnalyses::none();
  }

  return PreservedAnalyses::all();
}

static llvm::PassPluginLibraryInfo getLowerHiddenIntrinsicsPluginInfo() {
  return {LLVM_PLUGIN_API_VERSION, "LowerHiddenIntrinsics", LLVM_VERSION_STRING,
          [](PassBuilder &PB) {
            PB.registerPipelineParsingCallback(
                [](StringRef Name, FunctionPassManager &FPM,
                   ArrayRef<PassBuilder::PipelineElement>) {
                  if (Name == "lower-hidden-intrinsics") {
                    FPM.addPass(LowerHiddenIntrinsicsPass());
                    return true;
                  }
                  return false;
                });
            PB.registerPipelineStartEPCallback(
                [](ModulePassManager &MPM, OptimizationLevel) {
                  MPM.addPass(createModuleToFunctionPassAdaptor(
                      LowerHiddenIntrinsicsPass()));
                });
          }};
}

extern "C" LLVM_ATTRIBUTE_WEAK::llvm::PassPluginLibraryInfo
llvmGetPassPluginInfo() {
  return getLowerHiddenIntrinsicsPluginInfo();
}
