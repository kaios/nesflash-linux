; loader.s: the 4 KiB boot loader nesflash writes at CPU $F000 of the cart.
;
; Written for nesflash and placed in the public domain. It replaces the loader
; stub that the Windows tool (nes_flash_20250304.exe) embeds, and performs the
; same sequence of hardware writes. tests/stubsim.py checks this in a 6502
; simulation, and can compare it with the original stub if you have one
; (see tools/extract_stub.py).
;
; The cart is a CHR-RAM multicart. nesflash writes the game's PRG and CHR
; linearly into flash, then this loader at $F000 of the last bank. At power-on
; the loader:
;   1. turns rendering and sound off and lets the PPU warm up (11 frames),
;   2. copies the CHR data from flash into CHR-RAM, 8 KiB per pass, using the
;      cart's outer-bank registers ($5000/$5100) and its MMC3-style bank
;      registers ($8000/$8001),
;   3. writes the game's mapper settings to $5000-$5700 and jumps through the
;      game's reset vector.
; Step 2 switches the bank this ROM lives in, so it runs from RAM at $0400.
;
; nesflash fills in the metadata block at $F000 (see src/nesrom.h):
;   +$00 "852" signature, +$03 title, then
;   +$20/$21  outer bank ($5000/$5100) while copying CHR
;   +$22      number of 8 KiB CHR passes (at least one pass always runs)
;   +$23-$29  final values for $5000, $5100, $5200, $5400, $5500, $5600, $5700

PPUCTRL   = $2000
PPUMASK   = $2001
PPUSTATUS = $2002
PPUADDR   = $2006
PPUDATA   = $2007
APUSTATUS = $4015
APUFRAME  = $4017
BANKSEL   = $8000          ; MMC3-style: register number
BANKDATA  = $8001          ;             value
WINDOW    = $8000          ; 8 KiB PRG window selected by register 6

; zero-page work area
cfg       = $10            ; 10 bytes: copy of metadata +$20..+$29
pass      = $1A            ; current CHR pass
base      = $1B            ; pass * 8, CHR bank base for the pass
src       = $1C            ; 2 bytes: copy pointer

.import __RAMCODE_LOAD__, __RAMCODE_RUN__, __RAMCODE_SIZE__

.segment "META"
meta:   .res $40, $00      ; filled in by nesflash

.segment "CODE"
reset:
        sei
        cld
        ldx #$FF
        txs
        inx                         ; X = 0
        stx PPUCTRL                 ; NMI off
        stx PPUMASK                 ; rendering off
        ldy #11                     ; let the PPU settle
@settle:
        jsr wait_vblank
        dey
        bne @settle
        stx APUSTATUS               ; silence all sound channels

        ldx #9                      ; keep the metadata: the bank switches below
@keep:  lda meta+$20,x              ; may move this ROM away
        sta cfg,x
        dex
        bpl @keep

        ldx #0                      ; move the copy routine to RAM
@move:  lda __RAMCODE_LOAD__,x
        sta __RAMCODE_RUN__,x
        inx
        cpx #<__RAMCODE_SIZE__
        bne @move
        jmp copy_chr

wait_vblank:
        bit PPUSTATUS
        bmi wait_vblank             ; wait for the flag to clear...
@set:   bit PPUSTATUS
        bpl @set                    ; ...then for the next vertical blank
        rts

nmi_irq:
        rti

; ---------------------------------------------------------------------------
; Runs from RAM.
.segment "RAMCODE"
copy_chr:
        lda cfg+0
        sta $5000
        lda cfg+1
        sta $5100
        lda #0
        sta pass
@pass:
        lda #6                      ; PRG window at $8000 = 8 KiB bank <pass>
        sta BANKSEL
        lda pass
        sta BANKDATA
        asl a                       ; CHR banks for this pass start at pass*8 KiB
        asl a
        asl a
        sta base
        ldy #0                      ; registers 0-5: two 2 KiB and four 1 KiB banks
@chr:   sty BANKSEL
        lda base
        clc
        adc chr_offset,y
        sta BANKDATA
        iny
        cpy #6
        bne @chr

        lda #$00                    ; copy the window to PPU $0000-$1FFF
        sta PPUADDR
        sta PPUADDR
        sta src
        lda #>WINDOW
        sta src+1
        ldx #$20                    ; 32 pages = 8 KiB
        ldy #0
@copy:  lda (src),y
        sta PPUDATA
        iny
        bne @copy
        inc src+1
        dex
        bne @copy

        inc pass
        lda pass
        cmp cfg+2
        bcc @pass

        lda #$00
        sta PPUADDR
        sta PPUADDR
        lda #$C0                    ; APU frame IRQ off
        sta APUFRAME
        ldx #9                      ; wait 9 more frames
@frame: bit PPUSTATUS
        bmi @frame
@vbl:   bit PPUSTATUS
        bpl @vbl
        dex
        bne @frame

        ldx #$FF
        txs
        lda cfg+3                   ; the game's mapper settings
        sta $5000
        lda cfg+4
        sta $5100
        lda cfg+5
        sta $5200
        lda cfg+6
        sta $5400
        lda cfg+7
        sta $5500
        lda cfg+8
        sta $5600
        lda cfg+9
        sta $5700
        lda #0                      ; start the game with A = X = Y = 0
        tax
        tay
        jmp ($FFFC)

chr_offset:
        .byte 0, 2, 4, 5, 6, 7

.segment "VECTORS"
        .addr nmi_irq, reset, nmi_irq
