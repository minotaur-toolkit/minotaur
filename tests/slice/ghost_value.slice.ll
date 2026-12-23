; %q only exists on the path through %b, so it is a ghost input: the slice
; reads it, a rewrite of the root cannot. %t is computed before the branch and
; is an ordinary input.
; CHECK: define i32 @cut(i1 noundef %in0, i32 %in1, i32 "minotaur-ghost" %ghost0) {
; CHECK: %phi1 = phi i32 [ %add0, %bb1 ], [ %ghost0, %bb2 ]

declare i32 @g()
define i32 @f(i32 %x, i1 %c) {
entry:
  %t = call i32 @g()
  br i1 %c, label %a, label %b
a:
  %p = add i32 %t, 1
  br label %join
b:
  %q = call i32 @g()
  br label %join
join:
  %root = phi i32 [ %p, %a ], [ %q, %b ]
  ret i32 %root
}
