; RUN: llvm-as < %s | llvm-dis | FileCheck %s --check-prefix=ROUNDTRIP
; RUN: opt -S -passes=deadargelim < %s | FileCheck %s

; ROUNDTRIP: define i32 @select_arg(i32 eatable %drop, i32 %keep)
; CHECK-LABEL: define i32 @select_arg(i32 %keep)
; CHECK: ret i32 %keep
define i32 @select_arg(i32 eatable %drop, i32 %keep) {
  ret i32 %keep
}

; CHECK-LABEL: define i32 @caller()
; CHECK: call i32 @select_arg(i32 2)
define i32 @caller() {
  %r = call i32 @select_arg(i32 1, i32 2)
  ret i32 %r
}
