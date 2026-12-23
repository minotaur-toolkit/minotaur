; The call sees a value that depends on what the freeze picked. A copy of the
; freeze would pick again, so it stays outside the slice.
; CHECK: other code sees the choice of
; CHECK: define i32 @cut(i32 noundef %in0) {
; CHECK: %add0 = add i32 %in0, 1
; CHECK-NOT: %add0 = freeze

declare void @use(i32)
define i32 @f(i32 %x) {
  %fr = freeze i32 %x
  %a = add i32 %fr, 1
  call void @use(i32 %a)
  %root = and i32 %a, 1
  ret i32 %root
}
