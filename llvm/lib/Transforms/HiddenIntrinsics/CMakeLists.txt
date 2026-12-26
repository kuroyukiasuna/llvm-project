add_llvm_pass_plugin(LowerHiddenIntrinsics
  LowerHiddenIntrinsics.cpp

  DEPENDS
  intrinsics_gen

  BUILDTREE_ONLY
)
