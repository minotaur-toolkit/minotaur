; TEST-ARGS: -minotaur-no-slice -minotaur-query-to=5 -minotaur-slice-to=30 -verify-each
; A rewrite found on the inference clone must be emitted in the original function.
; CHECK-FINAL-REGEX: = (add i8 %x, 3|sub i8 %x, -3)

define i8 @no_slice_final(i8 %x) {
  %a = add i8 %x, 1
  %b = add i8 %a, 2
  ret i8 %b
}
