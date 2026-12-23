; A rewrite that costs nothing is the best one there is: the value is one of
; its inputs.
; TEST-ARGS: -minotaur-query-to=10
; CHECK-FINAL: ret i32 %x

define i32 @f(i32 %x) {
  %p = add i32 %x, 0
  ret i32 %p
}
