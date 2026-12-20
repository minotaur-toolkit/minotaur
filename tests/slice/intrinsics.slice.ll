; A call to an intrinsic without side effects is copied.
; CHECK: %__n0 = call i32 @llvm.smax.i32(i32 %__n2, i32 %__n3)
; CHECK: %__n1 = call i32 @llvm.ctpop.i32(i32 %__n0)

declare i32 @llvm.smax.i32(i32, i32)
declare i32 @llvm.ctpop.i32(i32)
define i32 @f(i32 %x, i32 %y) {
  %m = call i32 @llvm.smax.i32(i32 %x, i32 %y)
  %root = call i32 @llvm.ctpop.i32(i32 %m)
  ret i32 %root
}
