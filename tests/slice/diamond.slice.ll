; A phi is copied together with the link above its block: the two ways into
; it, from the block that decides between them. The slice has one way in and
; the copied compare picks the way.
; CHECK: define i32 @cut(i32 %in0, i32 %in1) {
; CHECK: %icmp0 = icmp sgt i32 %in0, 7
; CHECK: br i1 %icmp0, label %bb1, label %bb2
; CHECK: %phi3 = phi i32 [ %add1, %bb1 ], [ %shl2, %bb2 ]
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
