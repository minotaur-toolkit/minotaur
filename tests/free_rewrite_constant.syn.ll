; A rewrite that costs nothing is the best one there is: the value is a
; constant.
; TEST-ARGS: -minotaur-query-to=10
; CHECK-FINAL: ret i32 0

define i32 @f(i32 %x) {
  %p = xor i32 %x, %x
  ret i32 %p
}
