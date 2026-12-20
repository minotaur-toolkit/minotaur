; The link between %mid and %join is copied for the phi. What its branch tests
; is computed above the link, in a block of the chain, so it is copied as
; straight-line code. The link above %mid holds no value, but it can be left,
; so it is kept as a guard.
; CHECK: 4 instruction(s) in 5 block(s)
; CHECK: define i32 @cut(i32 %in0, i1 %in1, i32 %in2) {
; CHECK: %icmp0 = icmp sgt i32 %in0, 7
; CHECK: br i1 %in1, label %bb1, label %sink
; CHECK: br i1 %icmp0, label %bb2, label %bb3
; CHECK: %phi3 = phi i32 [ %add2, %bb2 ], [ %mul1, %bb3 ]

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
