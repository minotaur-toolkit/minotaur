; %one and %two form a cycle with two ways in. The root reads a value from
; each of them, so it needs the link above its block, and that link contains
; the cycle.
; CHECK: the link above end has a cycle
; CHECK: the root cannot be copied, skipping
; CHECK-NOT: define

declare i1 @c()
define i64 @f(i64 %i) {
entry:
  %b = call i1 @c()
  br i1 %b, label %one, label %two
one:
  %x = phi i64 [ %i, %entry ], [ %y, %two ]
  %p = call i1 @c()
  br i1 %p, label %two, label %end
two:
  %y = phi i64 [ %i, %entry ], [ %x, %one ]
  %q = call i1 @c()
  br i1 %q, label %one, label %end
end:
  %root = phi i64 [ %x, %one ], [ %y, %two ]
  ret i64 %root
}
