  .syntax unified
  .thumb
  .section .vectors, "a", %progbits
  .align 2
  .global g_vectors
g_vectors:
  .word 0x20001A20
  .word Reset_Handler + 1
  .word Default_Handler + 1
  .word Default_Handler + 1
  .rept 10
  .word 0
  .endr
  .section .text.Default_Handler, "ax", %progbits
  .thumb_func
  .global Default_Handler
Default_Handler:
  b Default_Handler
  .section .text.Reset_Handler, "ax", %progbits
  .thumb_func
  .global Reset_Handler
Reset_Handler:
  bl td3_firmware_main
1: b 1b
