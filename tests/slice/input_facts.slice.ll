; A parameter carries what the function knows about the value it stands for:
; %b is never undefined, and %t keeps the range that its call promises.
; CHECK: define i32 @cut(i8 %in0, i32 %in1, i32 noundef %in2, i32 range(i32 0, 10) %in3) {

declare i32 @g()
declare i32 @opaque(i8)
define i32 @f(i8 %a, i32 noundef %b, i32 %c) {
entry:
  %z = zext i8 %a to i32
  %t = call i32 @g(), !range !0
  %nz = icmp ne i32 %c, 0
  br i1 %nz, label %body, label %out
body:
  %x1 = mul i32 %z, %b
  %x2 = xor i32 %x1, %t
  %root = udiv i32 %x2, %c
  ret i32 %root
out:
  ret i32 0
}
!0 = !{i32 0, i32 10}
