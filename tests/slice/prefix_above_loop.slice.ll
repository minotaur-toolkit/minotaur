; %t and %u are computed once, before the loop, and the root runs in every
; iteration. A loop cannot be inside a region, so they are copied as
; straight-line code in front of it. The phi of the loop header is an input.
; CHECK: region of 1 block(s) from loop, 4 instruction(s), 2 in the prefix
; CHECK: define i32 @cut(i32 %in0, i32 %in1, i32 %in2) {
; CHECK: %mul0 = mul i32 %in0, 3
; CHECK: %add1 = add i32 %mul0, %in1
; CHECK: %add2 = add i32 %in2, %add1
; CHECK: %xor3 = xor i32 %add2, %mul0
; CHECK-NOT: br 
; CHECK-NOT: minotaur-ghost

declare i1 @g()
define i32 @f(i32 %x, i32 %y) {
entry:
  %t = mul i32 %x, 3
  %u = add i32 %t, %y
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %next, %loop ]
  %next = add i32 %i, %u
  %root = xor i32 %next, %t
  %c = call i1 @g()
  br i1 %c, label %loop, label %exit
exit:
  ret i32 %root
}
