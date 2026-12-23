; %y is only read by the freeze, which stays outside the slice because the
; call sees it. The slice then has no use for %y, nor for a parameter for %x.
; CHECK: define i32 @cut(i32 noundef %in0) {
; CHECK-NOT: add i32

declare void @use(i32)
define i32 @f(i32 %x) {
  %y = add i32 %x, 1
  %fr = freeze i32 %y
  call void @use(i32 %fr)
  %root = and i32 %fr, 1
  ret i32 %root
}
