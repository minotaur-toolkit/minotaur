; A phi is copied together with the two paths into it. The region starts at
; the block that decides between them, so the slice has one way in and the
; copied compare picks the path.
; CHECK: define i32 @cut(i32 %__n4, i32 %__n5) {
; CHECK: %__n0 = icmp sgt i32 %__n4, 7
; CHECK: br i1 %__n0, label %1, label %2
; CHECK: %__n3 = phi i32 [ %__n1, %1 ], [ %__n2, %2 ]
; CHECK-NOT: switch
; CHECK-NOT: sink
; CHECK-NOT: minotaur-ghost

define i32 @f(i32 %x, i32 %y) {
entry:
  %c = icmp sgt i32 %y, 7
  br i1 %c, label %a, label %b
a:
  %p = add i32 %x, 1
  br label %join
b:
  %q = shl i32 %y, 2
  br label %join
join:
  %root = phi i32 [ %p, %a ], [ %q, %b ]
  ret i32 %root
}
