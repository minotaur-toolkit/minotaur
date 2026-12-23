; Both calls have constant arguments, so each is a constant itself: a rewrite
; that costs nothing.
; CHECK-FINAL: store volatile double 1.000000e+00, ptr %P
; CHECK-FINAL: store volatile double -1.000000e+00, ptr %P

define void @trunc(ptr %P) {
  %B = tail call double @llvm.trunc.f64(double 1.5) nounwind
  store volatile double %B, ptr %P
  %C = tail call double @llvm.trunc.f64(double -1.5) nounwind
  store volatile double %C, ptr %P
  ret void
}

declare double @llvm.trunc.f64(double %Val)
