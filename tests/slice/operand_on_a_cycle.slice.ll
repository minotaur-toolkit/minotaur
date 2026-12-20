; The root reads a phi that sits on a cycle. The phi cannot be copied, but it
; dominates the root, so it is simply an input.
; CHECK: define i64 @cut(i64 %__n1) {
; CHECK: %__n0 = add i64 %__n1, 1
; CHECK-NOT: minotaur-ghost

declare i1 @c()
define i64 @f(i64 %i) {
entry:
  %b = call i1 @c()
  br i1 %b, label %one, label %two
one:
  %x = phi i64 [ %i, %entry ], [ %y, %two ]
  %root = add i64 %x, 1
  %p = call i1 @c()
  br i1 %p, label %two, label %end
two:
  %y = phi i64 [ %i, %entry ], [ %root, %one ]
  %q = call i1 @c()
  br i1 %q, label %one, label %end
end:
  ret i64 0
}
