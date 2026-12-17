; TEST-ARGS: -minotaur-query-to=10 -minotaur-slice-to=60
; Once %b is rewritten, %a is dead and must not be searched again.
; CHECK: [online] value is unused, skipping:  %a = add i8 %x, 1
; CHECK-FINAL-REGEX: = (add i8 %x, 3|sub i8 %x, -3)

define i8 @dead_operands(i8 %x) {
  %a = add i8 %x, 1
  %b = add i8 %a, 2
  ret i8 %b
}
