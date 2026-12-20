; A diamond in a loop body. The region is the body of one iteration; what
; comes from outside the loop is in the prefix, and the header phi is an
; input.
; CHECK: region of 3 block(s) from loop, 5 instruction(s), 1 in the prefix
; CHECK: %__n0 = mul i32 %__n5, 3
; CHECK: %__n2 = icmp eq i32 %__n1, 0
; CHECK: %__n4 = phi i32 [ %__n3, %1 ], [ %__n7, %0 ]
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
