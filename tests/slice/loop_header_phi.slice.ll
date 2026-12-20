; The phi of a loop header takes one of its values from the previous
; iteration. The edges into it cannot both be copied, so it has no slice.
; CHECK: region from entry has a cycle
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
