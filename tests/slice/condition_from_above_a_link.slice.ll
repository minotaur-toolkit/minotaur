; The link between %mid and %join is copied for the phi. What its branch tests
; is computed above the link, in a block of the chain, so it is copied as
; straight-line code. The link above %mid can be left, but its branch tests
; %e, which has nothing to do with the root, so it is not kept as a guard.
; CHECK: 4 instruction(s) in 4 block(s)
; CHECK: define i32 @cut(i32 %in0, i32 %in1) {
; CHECK: %icmp0 = icmp sgt i32 %in0, 7
; CHECK: br i1 %icmp0, label %bb1, label %bb2
; CHECK: %phi3 = phi i32 [ %add2, %bb1 ], [ %mul1, %bb2 ]
; CHECK-NOT: sink

define i32 @f(i32 %x, i32 %y, i1 %e) {
entry:
  %c = icmp sgt i32 %y, 7
  br i1 %e, label %mid, label %out
mid:
  %t = mul i32 %x, 3
  br i1 %c, label %a, label %b
a:
  %p = add i32 %t, 1
  br label %join
b:
  br label %join
join:
  %root = phi i32 [ %p, %a ], [ %t, %b ]
  ret i32 %root
out:
  ret i32 0
}
