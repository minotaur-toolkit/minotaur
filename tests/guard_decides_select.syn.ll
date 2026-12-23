; The root only runs when %x is not zero. The slice keeps that branch as a
; guard, so the select is known to take its second value.
; TEST-ARGS: -minotaur-query-to=10
; CHECK-FINAL: ret i32 %b

define i32 @f(i32 %x, i32 %a, i32 %b) {
entry:
  %nz = icmp ne i32 %x, 0
  br i1 %nz, label %body, label %out
body:
  %z = icmp eq i32 %x, 0
  %r = select i1 %z, i32 %a, i32 %b
  ret i32 %r
out:
  ret i32 0
}
