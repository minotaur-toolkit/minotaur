; The phi is not in the root's block. The link above its block is copied for
; it; the link between the phi and the root has one way through and is
; skipped, so the root follows as straight-line code.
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
