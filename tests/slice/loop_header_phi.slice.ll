; The phi of a loop header takes one of its values from the previous
; iteration, over an edge that comes from behind its block. The link above
; the block does not replay that edge, so the phi has no slice.
; CHECK: cannot be copied
; CHECK: the root cannot be copied, skipping
; CHECK-NOT: define

declare i1 @g()
define i32 @f(i32 %x) {
entry:
  br label %loop
loop:
  %root = phi i32 [ %x, %entry ], [ %next, %loop ]
  %next = add i32 %root, 1
  %c = call i1 @g()
  br i1 %c, label %loop, label %exit
exit:
  ret i32 %next
}
