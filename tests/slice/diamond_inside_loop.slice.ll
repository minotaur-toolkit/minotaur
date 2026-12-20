; A diamond in a loop body. The link above %latch is one iteration's way
; through the body. What comes from outside the loop is straight-line code,
; and the phi of the loop header is an input.
; CHECK: 5 instruction(s) in 3 block(s)
; CHECK: %mul0 = mul i32 %in0, 3
; CHECK: %icmp2 = icmp eq i32 %and1, 0
; CHECK: %phi4 = phi i32 [ %in2, %entry ], [ %add3, %bb1 ]
; CHECK-NOT: minotaur-ghost

declare i32 @g()
define i32 @f(i32 %x, i32 %n) {
entry:
  %t = mul i32 %x, 3
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %next, %latch ]
  %v = call i32 @g()
  %odd = and i32 %v, 1
  %c = icmp eq i32 %odd, 0
  br i1 %c, label %even, label %latch
even:
  %w = add i32 %v, %t
  br label %latch
latch:
  %root = phi i32 [ %w, %even ], [ %i, %loop ]
  %next = add i32 %i, 1
  %done = icmp ugt i32 %next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %root
}
