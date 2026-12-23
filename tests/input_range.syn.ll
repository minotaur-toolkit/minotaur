; The call promises a result below 256, and the slice passes that on, so the
; mask is known to do nothing.
; TEST-ARGS: -minotaur-query-to=10
; CHECK: range(i32 0, 256) %in0
; CHECK-FINAL: ret i32 %t

declare i32 @g()
define i32 @f() {
  %t = call i32 @g(), !range !0
  %r = and i32 %t, 255
  ret i32 %r
}
!0 = !{i32 0, i32 256}
