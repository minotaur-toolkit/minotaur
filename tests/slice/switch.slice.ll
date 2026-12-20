; A switch is copied like a branch. Two of its cases go to the block of the
; phi, which keeps one entry for each; the case that leaves the region goes
; to the sink.
; CHECK: switch i32 %in0, label %bb1 [
; CHECK: i32 2, label %sink
; CHECK: %phi1 = phi i32 [ %in1, %entry ], [ %in1, %entry ], [ %add0, %bb1 ]

define i32 @f(i32 %x, i32 %y) {
entry:
  %a = add i32 %x, %y
  switch i32 %x, label %left [ i32 0, label %join
                               i32 1, label %join
                               i32 2, label %out ]
left:
  br label %join
join:
  %p = phi i32 [ %a, %left ], [ %y, %entry ], [ %y, %entry ]
  %root = sub i32 %p, %y
  ret i32 %root
out:
  ret i32 0
}
