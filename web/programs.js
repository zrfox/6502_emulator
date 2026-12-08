// Sample programs for the demo machine. Each is assembled to $0600 when chosen.
//
// The machine: a 32x32 screen at $0200-$05FF (one byte per pixel, low 4 bits
// pick one of 16 colors, rows of 32 left to right), a new random byte at $FE
// before every instruction, and the last key pressed (lowercase ASCII) at $FF.
// BRK ($00) stops the program.

export const PROGRAMS = [
    {
        id: 'stripes',
        name: 'Rainbow stripes',
        about: 'Fills the screen with color stripes through a pointer in zero page, then shifts them one step per frame, forever. Uses indirect indexed addressing: STA ($10),Y.',
        source: `; Rainbow stripes
; ($10) points at the screen; Y walks one 256-byte page at a time.

screen_hi = $02
end_hi    = $06         ; first page after the screen

        LDX #0          ; X = frame counter
frame:  LDA #$00
        STA $10
        LDA #screen_hi
        STA $11
page:   LDY #0
pixel:  TYA
        LSR A           ; two pixels wide per color
        STX $12
        CLC
        ADC $12         ; shift by the frame counter
        STA ($10),Y
        INY
        BNE pixel
        INC $11         ; next page of the screen
        LDA $11
        CMP #end_hi
        BNE page
        INX             ; next frame: the stripes move
        JMP frame
`,
    },
    {
        id: 'random',
        name: 'Random pixels',
        about: 'Reads the random byte at $FE three times per pixel: once for each half of a screen address and once for the color.',
        source: `; Random pixels
; $FE holds a fresh random byte before every instruction.

loop:   LDA $FE
        STA $00         ; address low byte: anywhere in a page
        LDA $FE
        AND #$03        ; one of the four screen pages...
        CLC
        ADC #$02        ; ...$02 to $05
        STA $01
        LDA $FE         ; random color
        LDY #0
        STA ($00),Y
        JMP loop
`,
    },
    {
        id: 'paint',
        name: 'Paint',
        keys: 'Click the screen, then use W A S D or the arrow keys to move, and Space to change color.',
        about: 'Polls the keyboard byte at $FF, moves a cursor around the screen with 16-bit address math, and wraps at the edges.',
        source: `; Paint
; $00/$01 = cursor address on the screen, $02 = color.
; The last key pressed is at $FF; we clear it once handled.

        LDA #$10
        STA $00
        LDA #$03        ; start near the middle: $0310
        STA $01
        LDA #$01
        STA $02

loop:   LDY #0
        LDA $02
        STA ($00),Y     ; draw at the cursor
        LDA $FF
        BEQ loop        ; no key yet
        LDX #0
        STX $FF         ; key handled
        CMP #'w'
        BEQ up
        CMP #'s'
        BEQ down
        CMP #'a'
        BEQ left
        CMP #'d'
        BEQ right
        CMP #' '
        BNE loop
        INC $02         ; next color
        JMP loop

up:     LDA $00
        SEC
        SBC #32         ; one row up
        STA $00
        BCS clamp
        DEC $01
        JMP clamp
down:   LDA $00
        CLC
        ADC #32         ; one row down
        STA $00
        BCC clamp
        INC $01
        JMP clamp
left:   LDA $00
        SEC
        SBC #1
        STA $00
        BCS clamp
        DEC $01
        JMP clamp
right:  LDA $00
        CLC
        ADC #1
        STA $00
        BCC clamp
        INC $01

clamp:  LDA $01         ; keep the cursor on screen ($02-$05)
        CMP #$02
        BCS not_low
        LDA #$05        ; went off the top: wrap to the bottom
        STA $01
not_low: CMP #$06
        BCC loop
        LDA #$02        ; went off the bottom: wrap to the top
        STA $01
        JMP loop
`,
    },
    {
        id: 'fib',
        name: 'Fibonacci (step through it)',
        about: 'Writes the first 14 Fibonacci numbers to $10-$1D and stops at BRK. Press Step to watch A, X, the carry flag and the zero page change one instruction at a time.',
        source: `; Fibonacci
; Writes 0, 1, 1, 2, 3, 5, 8 ... 233 to $10-$1D, then stops.

        LDA #0
        STA $10
        LDA #1
        STA $11
        LDX #0
next:   LDA $10,X       ; a = fib(n)
        CLC
        ADC $11,X       ; + fib(n+1)
        STA $12,X       ; = fib(n+2)
        INX
        CPX #12         ; 14 numbers in all
        BNE next
        BRK             ; done
`,
    },
];
