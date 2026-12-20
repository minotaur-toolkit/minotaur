; The region starts at %mid. The compare that its branch tests is above it,
; so it goes to the prefix; the branch of %entry is not part of the slice.
; CHECK: region of 4 block(s) from mid, 4 instruction(s), 1 in the prefix
; CHECK: %icmp0 = icmp sgt i32 %in0, 7
; CHECK: br i1 %icmp0, label %bb1, label %bb2
; CHECK-NOT: sink
; CHECK-NOT: cut(i1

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
