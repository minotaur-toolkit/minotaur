; One of the edges into the phi comes from a block that never runs. It is
; left out of the slice.
; CHECK: %phi1 = phi i32 [ %add0, %bb1 ], [ %in1, %entry ]
; CHECK-NOT: i32 7

define i32 @f(i32 %x, i1 %c) {
entry:
  br i1 %c, label %a, label %join
a:
  %p = add i32 %x, 1
  br label %join
dead:
  br label %join
join:
  %root = phi i32 [ %p, %a ], [ %x, %entry ], [ 7, %dead ]
  ret i32 %root
}
