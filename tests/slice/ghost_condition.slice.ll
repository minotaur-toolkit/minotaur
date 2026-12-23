; The inner branch tests the result of a call made in %a. The call cannot be
; copied and its result does not exist at the root, so the condition is a
; ghost input.
; CHECK: define i32 @cut(i1 noundef %in0, i1 noundef "minotaur-ghost" %ghost0, i32 %in1) {
; CHECK: br i1 %ghost0, label %bb2, label %bb3

declare i1 @g()
define i32 @f(i32 %x, i1 %c) {
entry:
  br i1 %c, label %a, label %join
a:
  %d = call i1 @g()
  br i1 %d, label %a1, label %a2
a1:
  br label %join
a2:
  br label %join
join:
  %root = phi i32 [ 1, %a1 ], [ 2, %a2 ], [ %x, %entry ]
  ret i32 %root
}
