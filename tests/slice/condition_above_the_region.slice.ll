; The region starts at %mid. The compare that its branch tests is above it,
; so it goes to the prefix. The branch of %entry is not part of the region,
; but %mid is only reached one way through it, so it is kept as a guard.
; CHECK: region of 4 block(s) from mid, 4 instruction(s), 1 in the prefix, 1 guard(s)
; CHECK: define i32 @cut(i32 %in0, i1 %in1, i32 %in2) {
; CHECK: %icmp0 = icmp sgt i32 %in0, 7
; CHECK: br i1 %in1, label %bb0, label %sink
; CHECK: br i1 %icmp0, label %bb1, label %bb2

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
