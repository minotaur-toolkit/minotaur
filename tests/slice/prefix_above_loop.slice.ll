; %t and %u are computed once, before the loop, and the root runs in every
; iteration. A loop cannot be inside a region, so they are copied as
; straight-line code in front of it. The phi of the loop header is an input.
; CHECK: region of 1 block(s) from loop, 4 instruction(s), 2 in the prefix
; CHECK: define i32 @cut(i32 %__n4, i32 %__n5, i32 %__n6) {
; CHECK: %__n0 = mul i32 %__n4, 3
; CHECK: %__n1 = add i32 %__n0, %__n5
; CHECK: %__n2 = add i32 %__n6, %__n1
; CHECK: %__n3 = xor i32 %__n2, %__n0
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
