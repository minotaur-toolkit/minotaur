; %join is reached whichever way the branch goes, so the branch says nothing
; about when the root runs.
; CHECK: 0 guard(s)
; CHECK: %add0 = add i32 %in0, %in1
; CHECK-NOT: br

define i32 @f(i32 %x, i32 %y, i1 %c) {
entry:
  br i1 %c, label %a, label %join
a:
  br label %join
join:
  %root = add i32 %x, %y
  ret i32 %root
}
