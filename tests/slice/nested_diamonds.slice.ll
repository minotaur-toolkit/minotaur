; A phi that reads another phi: both diamonds and both conditions are in the
; slice.
; CHECK: region of 7 block(s) from entry
; CHECK: %__n0 = icmp slt i32 %__n6, %__n7
; CHECK: %__n1 = icmp eq i32 %__n8, 0
; CHECK: %__n3 = phi i32 [ %__n2, %2 ], [ %__n7, %3 ]
; CHECK: %__n5 = phi i32 [ %__n3, %4 ], [ %__n4, %5 ]
; CHECK-NOT: sink

define i32 @f(i32 %x, i32 %y, i32 %z) {
entry:
  %c = icmp slt i32 %x, %y
  br i1 %c, label %a, label %b
a:
  %d = icmp eq i32 %z, 0
  br i1 %d, label %a1, label %a2
a1:
  %p = add i32 %x, %z
  br label %aj
a2:
  br label %aj
aj:
  %m = phi i32 [ %p, %a1 ], [ %y, %a2 ]
  br label %join
b:
  %q = mul i32 %y, %z
  br label %join
join:
  %root = phi i32 [ %m, %aj ], [ %q, %b ]
  ret i32 %root
}
