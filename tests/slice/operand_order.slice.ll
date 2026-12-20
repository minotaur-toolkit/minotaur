; Where the order of operands has no meaning, a slice uses one order: values
; the slice computes come before its inputs, and inputs before constants.
; A comparison is turned around with its operands.
; CHECK: %mul0 = mul i32 %in0, 3
; CHECK: %add1 = add i32 %mul0, %in1
; CHECK: %icmp2 = icmp sgt i32 %add1, %in1
; CHECK-NOT: %icmp2 = icmp slt

define i1 @f(i32 %x, i32 %y) {
  %a = mul i32 3, %x
  %b = add i32 %y, %a
  %root = icmp slt i32 %y, %b
  ret i1 %root
}
