; %join is reached whichever way the branch goes. The link above it cannot be
; left and holds no value, so it is skipped.
; CHECK: 1 instruction(s) in 1 block(s)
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
