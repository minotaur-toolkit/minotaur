; A load and a call are not functions of their operands. They stay outside
; the slice and their results are inputs.
; CHECK: define i32 @cut(i32 %__n2, i32 %__n3, i32 %__n4) {
; CHECK: %__n0 = add i32 %__n2, %__n3

declare i32 @g(i32)
define i32 @f(ptr %p, i32 %x) {
  %l = load i32, ptr %p
  %c = call i32 @g(i32 %x)
  %a = add i32 %l, %c
  %root = mul i32 %a, %x
  ret i32 %root
}
