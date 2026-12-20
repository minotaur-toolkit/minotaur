; LONG-RUNNING
; CHECK:  (fcmp_ogt (var half %in0) (var half %in1) b1)
define i1 @src(half %0, half %1) {
if.then:
  %2 = fsub half %0, %1
  %3 = fcmp ogt half %2, 0.000000e+00
  ret i1 %3
}
