; The root only runs when %x is not zero. The region keeps the branch above
; it, so the slice says the same: the other way leads nowhere.
; CHECK: %__n1 = icmp eq i32 %__n4, 0
; CHECK: br i1 %__n1, label %sink, label %1
; CHECK: %__n2 = udiv i32 %__n0, %__n4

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
