; A phi that reads another phi: both diamonds and both conditions are in the
; slice.
; CHECK: region of 7 block(s) from entry
; CHECK: %icmp0 = icmp slt i32 %in0, %in1
; CHECK: %icmp1 = icmp eq i32 %in2, 0
; CHECK: %phi3 = phi i32 [ %add2, %bb2 ], [ %in1, %bb3 ]
; CHECK: %phi5 = phi i32 [ %phi3, %bb4 ], [ %mul4, %bb5 ]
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
