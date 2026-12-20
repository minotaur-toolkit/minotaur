; The root only runs when %x is not zero. The link above its block can be
; left, so the slice keeps its branch: the other way leads nowhere.
; CHECK: %icmp1 = icmp eq i32 %in1, 0
; CHECK: br i1 %icmp1, label %sink, label %bb1
; CHECK: %udiv2 = udiv i32 %mul0, %in1

define i32 @f(i32 %x, i32 %y) {
entry:
  %t = mul i32 %y, 3
  %c = icmp eq i32 %x, 0
  br i1 %c, label %out, label %body
body:
  %root = udiv i32 %t, %x
  ret i32 %root
out:
  ret i32 0
}
