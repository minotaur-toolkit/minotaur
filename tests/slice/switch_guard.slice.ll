; A switch can be a guard: the root's block is reached for two of its cases.
; CHECK: switch i32 %in0, label %sink [
; CHECK: i32 3, label %bb0
; CHECK: i32 5, label %bb0
; CHECK: %mul0 = mul i32 %in0, %in1

define i32 @f(i32 %x, i32 %y) {
entry:
  switch i32 %x, label %out [ i32 3, label %body
                              i32 5, label %body ]
body:
  %root = mul i32 %x, %y
  ret i32 %root
out:
  ret i32 0
}
