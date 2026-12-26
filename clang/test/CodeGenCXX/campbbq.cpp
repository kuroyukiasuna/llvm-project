// RUN: %clang_cc1 -std=c++17 -emit-llvm -o - %s | FileCheck %s

struct Box {
  [[campbbq::eye_unopenable]] int value;
};

// CHECK-LABEL: define {{.*}}@update(
// CHECK-SAME: i32 {{.*}}eatable
// CHECK: call void @llvm.hidden.store.i32.p0
// CHECK: call i32 @llvm.hidden.load.i32.p0
extern "C" int update(Box *box, [[campbbq::eatable]] int unused) {
  box->value = 42;
  return box->value;
}
