; The phi is not in the root's block. It is copied all the same, because
; every edge into its block is inside the region.
; CHECK: region of 5 block(s) from entry
; CHECK: %phi2 = phi i32 [ %add0, %bb1 ], [ %shl1, %bb2 ]
; CHECK: %xor3 = xor i32 %phi2, %in1
; CHECK-NOT: minotaur-ghost

define i32 @f(i32 %x, i32 %y, i1 %c) {
entry:
  br i1 %c, label %a, label %b
a:
  %p = add i32 %x, 1
  br label %join
b:
  %q = shl i32 %y, 2
  br label %join
join:
  %m = phi i32 [ %p, %a ], [ %q, %b ]
  br label %tail
tail:
  %root = xor i32 %m, %x
  ret i32 %root
}
