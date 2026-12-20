; Pointers are not handled.
; CHECK: the root cannot be copied, skipping
; CHECK-NOT: define

define ptr @f(ptr %p, i64 %i) {
  %root = getelementptr i8, ptr %p, i64 %i
  ret ptr %root
}
