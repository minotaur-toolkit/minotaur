; A value computed in one block: the slice is its operand tree, and the
; function's arguments are its inputs.
; CHECK: define i32 @cut(i32 %__n3, i32 %__n4) {
; CHECK: %__n0 = add i32 %__n3, %__n4
; CHECK: %__n1 = mul i32 %__n0, %__n3
; CHECK: %__n2 = sub i32 %__n1, %__n4
; CHECK-NOT: br 
; CHECK-NOT: sink

define i32 @f(i32 %x, i32 %y) {
  %a = add i32 %x, %y
  %b = mul i32 %a, %x
  %root = sub i32 %b, %y
  ret i32 %root
}
