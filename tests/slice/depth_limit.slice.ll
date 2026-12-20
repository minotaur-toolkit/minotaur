; The operand tree is followed five instructions deep; what lies beyond is
; an input.
; CHECK: define i32 @cut(i32 %__n5) {
; CHECK: %__n0 = add i32 %__n5, 3
; CHECK-NOT: , 2
; CHECK-NOT: , 1

define i32 @f(i32 %x) {
  %a = add i32 %x, 1
  %b = add i32 %a, 2
  %c = add i32 %b, 3
  %d = add i32 %c, 4
  %e = add i32 %d, 5
  %g = add i32 %e, 6
  %root = add i32 %g, 7
  ret i32 %root
}
