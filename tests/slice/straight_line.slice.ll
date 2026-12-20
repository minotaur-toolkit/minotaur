; A value computed in one block: the slice is its operand tree, and the
; function's arguments are its inputs.
; CHECK: define i32 @cut(i32 %in0, i32 %in1) {
; CHECK: %add0 = add i32 %in0, %in1
; CHECK: %mul1 = mul i32 %add0, %in0
; CHECK: %sub2 = sub i32 %mul1, %in1
; CHECK-NOT: br 
; CHECK-NOT: sink

define i32 @f(i32 %x, i32 %y) {
  %a = add i32 %x, %y
  %b = mul i32 %a, %x
  %root = sub i32 %b, %y
  ret i32 %root
}
