;; wpa_sha1.asm -- SHA-1 (FIPS 180-4) and HMAC-SHA-1 (RFC 2104) for the
;; PIC18, called from SDCC's C (the API is in board.h): what WPA2-PSK's
;; 4-way handshake is made of (the PRF that gives the PTK, the MIC of the
;; EAPOL-Key frames; IEEE 802.11-2016 12.7). The same shape as the loader's
;; SHA-256 (src/loader/sha256.asm, where the choices are argued): every
;; working variable in the access bank, little-endian words so that one
;; routine adds any word to any word, the message bytes stored at blen ^ 3
;; so that the block is its sixteen words and the schedule works in that
;; ring in place. SDCC's SHA-1 measured 119 207 cycles a block on this core
;; (emulator/v1/wpa, 2026-11-16).
;;
;; The C API: hmac1_init(key, klen) with a key of up to 64 bytes,
;; hmac1_update(p, n), hmac1_final(out) which writes the 20 bytes. SDCC's
;; pic16 convention: the arguments on its software stack, the first at
;; FSR2 + 2 once the callee has made FSR2 its frame (ENTER/LEAVE). BSR is
;; never touched. CLRWDT once per block.
;; Own code from the standard's text; nothing taken from another project.

        radix   dec
        #include <p18cxxx.inc>

        global  _hmac1_init, _hmac1_update, _hmac1_final

;; ---------------------------------------------------------------- RAM ---
;; SDCC keeps its own registers in the access bank (23 bytes of its 96), the
;; AES next door needs 40: the hash's scratch is the AES state, aes_s, which
;; holds nothing between two AES calls -- and no AES call happens inside an
;; HMAC (wpa.c: a frame is read whole, then hashed, then answered).
        extern  _aes_s
S1_ACS  udata_acs
total   res 2                           ; bytes hashed (a message is far below 8 KB)
blen    res 1                           ; bytes in the block
v       res 20                          ; a..e, 4 bytes each, little-endian
i       res 1                           ; the round
;; x: a word being worked on; y: f(b, c, d); cnt: bytes left to feed; ptr:
;; the caller's out pointer; sav: FSR2 around compress; f2h: FSR2H around an
;; HMAC call; n: a loop count.
#define x (_aes_s+0)
#define y (_aes_s+4)
#define cnt (_aes_s+8)
#define ptr (_aes_s+10)
#define sav (_aes_s+12)
#define f2h (_aes_s+14)
#define n (_aes_s+15)

S1_RAM  udata
h       res 20                          ; the hash, five little-endian words
blk     res 64                          ; the block: sixteen little-endian words, the schedule's ring
key     res 64                          ; the HMAC key, zero-padded and xored with the pad

#define VA (v+0)
#define VB (v+4)
#define VC (v+8)
#define VD (v+12)
#define VE (v+16)

;; ------------------------------------------------------------- tables ---
S1_TAB  code
;; H0 then the four K, little-endian words.
h0:     db 0x01,0x23,0x45,0x67, 0x89,0xab,0xcd,0xef, 0xfe,0xdc,0xba,0x98, 0x76,0x54,0x32,0x10
        db 0xf0,0xe1,0xd2,0xc3
kt:     db 0x99,0x79,0x82,0x5a, 0xa1,0xeb,0xd9,0x6e, 0xdc,0xbc,0x1b,0x8f, 0xd6,0xc1,0x62,0xca

;; --------------------------------------------------------------- code ---
S1_CODE code

ENTER   macro
        movff   FSR2L, POSTDEC1
        movff   FSR1L, FSR2L
        movff   FSR2H, f2h
        endm
LEAVE   macro
        movff   f2h, FSR2H
        movff   PREINC1, FSR2L
        return
        endm

TBLPTR_SET macro addr
        movlw   low addr
        movwf   TBLPTRL
        movlw   high addr
        movwf   TBLPTRH
        movlw   upper addr
        movwf   TBLPTRU
        endm

;; --- init: h = H0, no bytes yet --------------------------------------------
s_init: TBLPTR_SET h0
        lfsr    0, h
        movlw   20
        movwf   n, A
init_l: tblrd*+
        movff   TABLAT, POSTINC0
        decfsz  n, F, A
        bra     init_l
        clrf    blen, A
        clrf    total, A
        clrf    total+1, A
        return

;; --- one message byte in WREG; the block compressed when full --------------
s_byte: movwf   PRODL
        lfsr    0, blk
        movf    blen, W, A
        xorlw   3                       ; blk[blen ^ 3]: the word little-endian
        addwf   FSR0L, F
        movlw   0
        addwfc  FSR0H, F
        movff   PRODL, INDF0
        incf    blen, F, A
        btfss   blen, 6, A              ; 64?
        return
        clrf    blen, A
        ;; falls into compress

;; --- compress: h += f(h, blk) ------------------------------------------------
compress:
        movff   FSR2L, sav
        movff   FSR2H, sav+1
        lfsr    0, h                    ; a..e = h
        lfsr    2, v
        movlw   20
        rcall   copy
        clrf    i, A
round:  movlw   0xF0                    ; from round 16: W[i] = rol1(W[i] ^ W[i+2] ^ W[i+8] ^ W[i+13])
        andwf   i, W, A
        bz      sched_x
        movlw   0
        rcall   wptr
        rcall   ld_x
        movlw   2
        rcall   xor_w
        movlw   8
        rcall   xor_w
        movlw   13
        rcall   xor_w
        rlcf    x+3, W, A               ; bit 31 into the carry
        rlcf    x, F, A
        rlcf    x+1, F, A
        rlcf    x+2, F, A
        rlcf    x+3, F, A
        movlw   0
        rcall   wptr
        rcall   st_x
sched_x:
        movlw   0                       ; e += W[i]
        rcall   wptr
        rcall   add_e
        rcall   f_k                     ; e += K, y = f(b, c, d)
        lfsr    0, y                    ; e += f
        rcall   add_e
        lfsr    0, VA                   ; e += rol5(a): a byte to the left, three bits back
        rcall   ld_x
        movf    x+3, W, A
        movff   x+2, x+3
        movff   x+1, x+2
        movff   x, x+1
        movwf   x, A
        rcall   ror1
        rcall   ror1
        rcall   ror1
        lfsr    0, x
        rcall   add_e
        lfsr    0, VB                   ; b = rol30(b): two bits to the right
        rcall   ld_x
        rcall   ror1
        rcall   ror1
        lfsr    0, VB
        rcall   st_x
        lfsr    0, VE                   ; x = e, the next a
        rcall   ld_x
        lfsr    0, VD+3                 ; e = d, d = c, c = b, b = a: 16 bytes, downwards
        lfsr    2, VE+3
        movlw   16
        movwf   n, A
shift_l:
        movf    POSTDEC0, W
        movwf   POSTDEC2
        decfsz  n, F, A
        bra     shift_l
        lfsr    0, VA
        rcall   st_x
        incf    i, F, A
        movlw   80
        cpfseq  i, A
        bra     round
        lfsr    0, v                    ; h += a..e
        lfsr    2, h
        movlw   5
        movwf   n, A
fin_l:  rcall   add_w
        decfsz  n, F, A
        bra     fin_l
        clrwdt
        movff   sav, FSR2L
        movff   sav+1, FSR2H
        return

;; e += K of this round's quarter; y = f(b, c, d) of this quarter.
f_k:    clrf    n, A
        movlw   20
        cpfslt  i, A
        incf    n, F, A
        movlw   40
        cpfslt  i, A
        incf    n, F, A
        movlw   60
        cpfslt  i, A
        incf    n, F, A
        TBLPTR_SET kt
        rlncf   n, W, A
        rlncf   WREG, W
        addwf   TBLPTRL, F
        movlw   0
        addwfc  TBLPTRH, F
        lfsr    2, VE
        tblrd*+
        movf    TABLAT, W
        addwf   POSTINC2, F
        tblrd*+
        movf    TABLAT, W
        addwfc  POSTINC2, F
        tblrd*+
        movf    TABLAT, W
        addwfc  POSTINC2, F
        tblrd*+
        movf    TABLAT, W
        addwfc  POSTINC2, F
        btfsc   n, 0, A
        bra     f_par
        btfsc   n, 1, A
        bra     f_maj
CH_B    macro   o                       ; d ^ (b & (c ^ d))
        movf    VC+o, W, A
        xorwf   VD+o, W, A
        andwf   VB+o, W, A
        xorwf   VD+o, W, A
        movwf   y+o, A
        endm
        CH_B    0
        CH_B    1
        CH_B    2
        CH_B    3
        return
PAR_B   macro   o                       ; b ^ c ^ d
        movf    VB+o, W, A
        xorwf   VC+o, W, A
        xorwf   VD+o, W, A
        movwf   y+o, A
        endm
f_par:  PAR_B   0
        PAR_B   1
        PAR_B   2
        PAR_B   3
        return
MAJ_B   macro   o                       ; (b & (c ^ d)) ^ (c & d)
        movf    VC+o, W, A
        xorwf   VD+o, W, A
        andwf   VB+o, W, A
        movwf   y+o, A
        movf    VC+o, W, A
        andwf   VD+o, W, A
        xorwf   y+o, F, A
        endm
f_maj:  MAJ_B   0
        MAJ_B   1
        MAJ_B   2
        MAJ_B   3
        return

;; --- the padding and the length, the last block compressed ------------------
s_final:
        movlw   0x80
        rcall   s_byte
pad_l:  movlw   56
        cpfseq  blen, A
        bra     pad_0
        bra     pad_x
pad_0:  movlw   0
        rcall   s_byte
        bra     pad_l
pad_x:  movff   total, x                ; the length in bits: total << 3, 19 bits
        movff   total+1, x+1
        clrf    x+2, A
        movlw   3
        movwf   n, A
len_l:  bcf     STATUS, C
        rlcf    x, F, A
        rlcf    x+1, F, A
        rlcf    x+2, F, A
        decfsz  n, F, A
        bra     len_l
        movlw   5                       ; big-endian, 8 bytes; the last one compresses
        movwf   n, A
len_0:  movlw   0
        rcall   s_byte
        decfsz  n, F, A
        bra     len_0
        movf    x+2, W, A
        rcall   s_byte
        movf    x+1, W, A
        rcall   s_byte
        movf    x, W, A
        bra     s_byte

;; --- hmac1_init(k, klen): key = k padded to 64 bytes ^ 0x36, hashed; then ^ 0x5C
_hmac1_init:
        ENTER
        movlw   2
        movff   PLUSW2, FSR0L
        movlw   3
        movff   PLUSW2, FSR0H           ; FSR0 = k
        movlw   4
        movf    PLUSW2, W
        movwf   i, A                    ; klen
        lfsr    2, key
        movlw   64
        movwf   n, A
ki_l:   movlw   0
        tstfsz  i, A
        bra     ki_k
        bra     ki_s
ki_k:   decf    i, F, A
        movf    POSTINC0, W
ki_s:   xorlw   0x36
        movwf   POSTINC2
        decfsz  n, F, A
        bra     ki_l
        rcall   s_init
        rcall   feed_key
        lfsr    0, key                  ; ready for the outer pass: 0x36 ^ 0x5C
        movlw   64
        movwf   n, A
ko_l:   movlw   0x6A
        xorwf   POSTINC0, F
        decfsz  n, F, A
        bra     ko_l
        LEAVE

;; --- hmac1_update(p, n) ------------------------------------------------------
_hmac1_update:
        ENTER
        movlw   4
        movff   PLUSW2, cnt
        movlw   5
        movff   PLUSW2, cnt+1
        movlw   2
        movff   PLUSW2, ptr
        movlw   3
        movff   PLUSW2, ptr+1
        movff   ptr, FSR2L
        movff   ptr+1, FSR2H
        rcall   feed
        LEAVE

;; --- hmac1_final(out): the inner digest, then the outer pass over it --------
_hmac1_final:
        ENTER
        movlw   2
        movff   PLUSW2, ptr
        movlw   3
        movff   PLUSW2, ptr+1
        rcall   s_final
        rcall   digest
        rcall   s_init
        rcall   feed_key
        movff   ptr, FSR2L
        movff   ptr+1, FSR2H
        movlw   20
        movwf   cnt, A
        clrf    cnt+1, A
        rcall   feed
        rcall   s_final
        rcall   digest
        LEAVE

;; feed: cnt bytes from FSR2 into the hash, counted in total.
feed_key:
        lfsr    2, key
        movlw   64
        movwf   cnt, A
        clrf    cnt+1, A
feed:   movf    cnt, W, A
        addwf   total, F, A
        movf    cnt+1, W, A
        addwfc  total+1, F, A
feed_l: movf    cnt, W, A
        iorwf   cnt+1, W, A
        bz      feed_x
        movf    POSTINC2, W
        rcall   s_byte
        decf    cnt, F, A
        btfss   STATUS, C
        decf    cnt+1, F, A
        bra     feed_l
feed_x: return

;; digest: the hash's 20 bytes to ptr, each word's bytes big-endian.
digest: movff   ptr, FSR2L
        movff   ptr+1, FSR2H
        lfsr    0, h
        movlw   5
        movwf   n, A
dg_l:   movlw   3
        movf    PLUSW0, W
        movwf   POSTINC2
        movlw   2
        movf    PLUSW0, W
        movwf   POSTINC2
        movlw   1
        movf    PLUSW0, W
        movwf   POSTINC2
        movf    POSTINC0, W
        movwf   POSTINC2
        movlw   3
        addwf   FSR0L, F
        movlw   0
        addwfc  FSR0H, F
        decfsz  n, F, A
        bra     dg_l
        return

;; --- helpers ----------------------------------------------------------------
copy:   movwf   n, A                    ; W bytes from FSR0 to FSR2
copy_l: movff   POSTINC0, POSTINC2
        decfsz  n, F, A
        bra     copy_l
        return

;; FSR0 = &blk[(i + W) & 15]: the schedule's ring.
wptr:   addwf   i, W, A
        andlw   15
        mullw   4
        lfsr    0, blk
        movf    PRODL, W
        addwf   FSR0L, F
        movlw   0
        addwfc  FSR0H, F
        return

ld_x:   movff   POSTINC0, x             ; x = the word at FSR0
        movff   POSTINC0, x+1
        movff   POSTINC0, x+2
        movff   POSTINC0, x+3
        return
st_x:   movff   x, POSTINC0             ; the word at FSR0 = x
        movff   x+1, POSTINC0
        movff   x+2, POSTINC0
        movff   x+3, POSTINC0
        return
xor_w:  rcall   wptr                    ; x ^= W[i + WREG]
        movf    POSTINC0, W
        xorwf   x, F, A
        movf    POSTINC0, W
        xorwf   x+1, F, A
        movf    POSTINC0, W
        xorwf   x+2, F, A
        movf    POSTINC0, W
        xorwf   x+3, F, A
        return
ror1:   rrcf    x, W, A                 ; bit 0 into the carry
        rrcf    x+3, F, A
        rrcf    x+2, F, A
        rrcf    x+1, F, A
        rrcf    x, F, A
        return
add_e:  lfsr    2, VE                   ; e += the word at FSR0
add_w:  movf    POSTINC0, W             ; the word at FSR2 += the word at FSR0
        addwf   POSTINC2, F
        movf    POSTINC0, W
        addwfc  POSTINC2, F
        movf    POSTINC0, W
        addwfc  POSTINC2, F
        movf    POSTINC0, W
        addwfc  POSTINC2, F
        return

        end
