; The root is in a loop and reads a phi that a diamond in front of the loop
; computes. The link with the diamond is copied for the phi although the link
; below it, into the loop, is skipped: what a link computes stays the same
; until the root runs. The phi of the loop header is an input.
; CHECK: 5 instruction(s) in 5 block(s)
; CHECK: br i1 %in0, label %bb1, label %bb2
; CHECK: %phi2 = phi i32 [ %add0, %bb1 ], [ %shl1, %bb2 ]
; CHECK: br label %bb4
; CHECK: %add3 = add i32 %phi2, %in3
; CHECK: %xor4 = xor i32 %phi2, %add3
; CHECK-NOT: minotaur-ghost
; CHECK-NOT: sink

declare i1 @g()
define i32 @f(i32 %x, i32 %y, i1 %c) {
entry:
  br i1 %c, label %a, label %b
a:
  %p = add i32 %x, 1
  br label %join
b:
  %q = shl i32 %y, 2
  br label %join
join:
  %m = phi i32 [ %p, %a ], [ %q, %b ]
  br label %loop
loop:
  %i = phi i32 [ 0, %join ], [ %next, %loop ]
  %next = add i32 %i, %m
  %root = xor i32 %next, %m
  %d = call i1 @g()
  br i1 %d, label %loop, label %exit
exit:
  ret i32 %root
}
