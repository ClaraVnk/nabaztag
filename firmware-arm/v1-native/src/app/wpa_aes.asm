;; wpa_aes.asm -- AES-128 (FIPS-197), the CCM mode of CCMP (RFC 3610 with
;; M = 8 and L = 2, IEEE 802.11-2016 12.5.3) and the RFC 3394 key unwrap,
;; for the PIC18, called from SDCC's C (the API is in board.h). WPA2 on a
;; Prism 2.5 is the host's work (DESIGN.md section 10), and the host here
;; has 6 MIPS and 48 KB: the study of 2026-11-16 (emulator/v1/wpa) measured
;; SDCC's own AES at 43 848 cycles a block and several kilobytes.
;;
;; Written for size, not speed, the other way round from the study's
;; unrolled aes_gen.py (2 874 cycles, about 1 KB of code):
;; - one state (aes_s, access bank) and four loops: SubBytes through TBLRD
;;   from a table at a 256-byte boundary (TBLPTRL is the byte), ShiftRows
;;   as byte moves, MixColumns a column at a time, AddRoundKey;
;; - decryption, which only the key unwrap needs (about forty blocks per
;;   handshake), costs a second table and nothing else: InvShiftRows is
;;   ShiftRows three times, InvMixColumns is MixColumns three times (both
;;   are of order four), InvSubBytes is SubBytes with the other table;
;; - the round keys are expanded once per key into 176 bytes of RAM
;;   (aes_rk points at them), not at every block.
;; CCM is byte by byte, because the receive path is (prism.c rx_byte reads
;; the card's buffer as a stream and nothing is copied): ccm_dec and
;; ccm_enc take one byte in WREG and give one back.
;;
;; Registers: every variable is in the access bank or reached through an
;; FSR, so BSR is never touched. FSR0, PRODL/H, TBLPTR and TABLAT are
;; scratch for SDCC's pic16 port; FSR2 is its frame pointer, saved by each
;; entry point and restored on the way out; FSR1 (its stack) is left alone.
;; Own code from the standards' text; nothing taken from another project.

        radix   dec
        #include <p18cxxx.inc>

        global  _aes_s, _aes_rk, _aes_ptr
        global  _aes_expand, _aes_encrypt
  ifndef WPA_NO_GTK
        global  _aes_unwrap
  endif
        global  _ccm_b0, _ccm_aad, _ccm_x, _ccm_nomac
        global  _ccm_begin, _ccm_dec, _ccm_enc, _ccm_mic

;; ---------------------------------------------------------------- RAM ---
AES_ACS udata_acs
_aes_s  res 16                          ; the state, column by column
_aes_rk res 2                           ; -> the 176 bytes of round keys in use
_aes_ptr res 2                          ; -> the wrapped key (aes_unwrap)
t       res 4                           ; a column
mx      res 1                           ; its four bytes xored
n       res 1                           ; rounds left
m       res 1                           ; bytes left
rcon    res 1
f2      res 2                           ; the caller's FSR2
ci      res 1                           ; CCM: the place in the 16-byte block
cc      res 1                           ; the plaintext byte
co      res 1                           ; the byte given back
_ccm_nomac res 1                        ; bit 0: decrypt only (the second pass over a frame)
un      res 1                           ; unwrap: n, the outer and inner counts, t
uj      res 1
ui      res 1
ut      res 1
up      res 2                           ; -> R[i]

AES_RAM udata
_ccm_b0 res 16                          ; B0, then the counter block: flags, nonce (13), length or counter (2)
_ccm_aad res 32                         ; the two blocks of additional data
_ccm_x  res 16                          ; the CBC-MAC; after ccm_mic its first 8 bytes are the MIC
ks      res 16                          ; the keystream block

;; ------------------------------------------------------------- tables ---
;; At 256-byte boundaries just above the application's header (0x2040):
;; the low byte of the address is the byte looked up.
AES_SB  code    0x2100
sbox:   db 0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76
        db 0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0
        db 0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15
        db 0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75
        db 0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84
        db 0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf
        db 0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8
        db 0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2
        db 0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73
        db 0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb
        db 0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79
        db 0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08
        db 0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a
        db 0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e
        db 0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf
        db 0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
  ifndef WPA_NO_GTK
AES_ISB code    0x2200
isbox:  db 0x52,0x09,0x6a,0xd5,0x30,0x36,0xa5,0x38,0xbf,0x40,0xa3,0x9e,0x81,0xf3,0xd7,0xfb
        db 0x7c,0xe3,0x39,0x82,0x9b,0x2f,0xff,0x87,0x34,0x8e,0x43,0x44,0xc4,0xde,0xe9,0xcb
        db 0x54,0x7b,0x94,0x32,0xa6,0xc2,0x23,0x3d,0xee,0x4c,0x95,0x0b,0x42,0xfa,0xc3,0x4e
        db 0x08,0x2e,0xa1,0x66,0x28,0xd9,0x24,0xb2,0x76,0x5b,0xa2,0x49,0x6d,0x8b,0xd1,0x25
        db 0x72,0xf8,0xf6,0x64,0x86,0x68,0x98,0x16,0xd4,0xa4,0x5c,0xcc,0x5d,0x65,0xb6,0x92
        db 0x6c,0x70,0x48,0x50,0xfd,0xed,0xb9,0xda,0x5e,0x15,0x46,0x57,0xa7,0x8d,0x9d,0x84
        db 0x90,0xd8,0xab,0x00,0x8c,0xbc,0xd3,0x0a,0xf7,0xe4,0x58,0x05,0xb8,0xb3,0x45,0x06
        db 0xd0,0x2c,0x1e,0x8f,0xca,0x3f,0x0f,0x02,0xc1,0xaf,0xbd,0x03,0x01,0x13,0x8a,0x6b
        db 0x3a,0x91,0x11,0x41,0x4f,0x67,0xdc,0xea,0x97,0xf2,0xcf,0xce,0xf0,0xb4,0xe6,0x73
        db 0x96,0xac,0x74,0x22,0xe7,0xad,0x35,0x85,0xe2,0xf9,0x37,0xe8,0x1c,0x75,0xdf,0x6e
        db 0x47,0xf1,0x1a,0x71,0x1d,0x29,0xc5,0x89,0x6f,0xb7,0x62,0x0e,0xaa,0x18,0xbe,0x1b
        db 0xfc,0x56,0x3e,0x4b,0xc6,0xd2,0x79,0x20,0x9a,0xdb,0xc0,0xfe,0x78,0xcd,0x5a,0xf4
        db 0x1f,0xdd,0xa8,0x33,0x88,0x07,0xc7,0x31,0xb1,0x12,0x10,0x59,0x27,0x80,0xec,0x5f
        db 0x60,0x51,0x7f,0xa9,0x19,0xb5,0x4a,0x0d,0x2d,0xe5,0x7a,0x9f,0x93,0xc9,0x9c,0xef
        db 0xa0,0xe0,0x3b,0x4d,0xae,0x2a,0xf5,0xb0,0xc8,0xeb,0xbb,0x3c,0x83,0x53,0x99,0x61
        db 0x17,0x2b,0x04,0x7e,0xba,0x77,0xd6,0x26,0xe1,0x69,0x14,0x63,0x55,0x21,0x0c,0x7d
  endif

;; --------------------------------------------------------------- code ---
AES_CODE code

SAVE2   macro
        movff   FSR2L, f2
        movff   FSR2H, f2+1
        endm
;; the way out of every entry point: FSR2 back, WREG kept
rest2:  movff   f2, FSR2L
        movff   f2+1, FSR2H
        return

;; FSR0 = the round keys; TBLPTR's upper bytes on the S-box.
rkp:    movff   _aes_rk, FSR0L
        movff   _aes_rk+1, FSR0H
        clrf    TBLPTRU
        movlw   high sbox
        movwf   TBLPTRH
        return

;; --- void aes_expand(void): the key in aes_s -> 176 bytes at aes_rk -------
_aes_expand:
        SAVE2
        rcall   rkp
        lfsr    2, _aes_s
        movlw   16
        rcall   cp20
        movlw   1
        movwf   rcon, A
        movlw   10
        movwf   n, A
ex_r:   movlw   -3                      ; the previous word rotated, through the S-box
        rcall   ex_sub
        xorwf   rcon, W, A
        rcall   ex_put
        movlw   -3
        rcall   ex_sub
        rcall   ex_put
        movlw   -3
        rcall   ex_sub
        rcall   ex_put
        movlw   -7
        rcall   ex_sub
        rcall   ex_put
        movlw   12                      ; the other three words: rk[i-16] ^ rk[i-4]
        movwf   m, A
ex_l:   movlw   -4
        movf    PLUSW0, W
        rcall   ex_put
        decfsz  m, F, A
        bra     ex_l
        bcf     STATUS, C               ; rcon = xtime(rcon)
        rlcf    rcon, F, A
        movlw   0x1b
        btfsc   STATUS, C
        xorwf   rcon, F, A
        decfsz  n, F, A
        bra     ex_r
        bra     rest2
ex_sub: movf    PLUSW0, W
        movwf   TBLPTRL
        tblrd*
        movf    TABLAT, W
        return
ex_put: movwf   mx, A                   ; *FSR0++ = W ^ FSR0[-16]
        movlw   -16
        movf    PLUSW0, W
        xorwf   mx, W, A
        movwf   POSTINC0
        return

;; W bytes from FSR2 to FSR0, and from FSR0 to FSR2.
cp20:   movwf   m, A
cp20_l: movff   POSTINC2, POSTINC0
        decfsz  m, F, A
        bra     cp20_l
        return
cp02:   movwf   m, A
cp02_l: movff   POSTINC0, POSTINC2
        decfsz  m, F, A
        bra     cp02_l
        return

;; --- the four steps of a round, on aes_s ----------------------------------
ark:    lfsr    2, _aes_s               ; ^= 16 bytes of round key at FSR0, which moves on
        movlw   16
        movwf   m, A
ark_l:  movf    POSTINC0, W
        xorwf   POSTINC2, F
        decfsz  m, F, A
        bra     ark_l
        return

sub:    lfsr    2, _aes_s               ; each byte through the table TBLPTRH names
        movlw   16
        movwf   m, A
sub_l:  movff   INDF2, TBLPTRL
        tblrd*
        movff   TABLAT, POSTINC2
        decfsz  m, F, A
        bra     sub_l
        return

shift:  movf    _aes_s+1, W, A          ; row 1 one place, row 2 two, row 3 three
        movff   _aes_s+5, _aes_s+1
        movff   _aes_s+9, _aes_s+5
        movff   _aes_s+13, _aes_s+9
        movwf   _aes_s+13, A
        movf    _aes_s+2, W, A
        movff   _aes_s+10, _aes_s+2
        movwf   _aes_s+10, A
        movf    _aes_s+6, W, A
        movff   _aes_s+14, _aes_s+6
        movwf   _aes_s+14, A
        movf    _aes_s+3, W, A
        movff   _aes_s+15, _aes_s+3
        movff   _aes_s+11, _aes_s+15
        movff   _aes_s+7, _aes_s+11
        movwf   _aes_s+7, A
        return

MIXB    macro   p, q                    ; *FSR2++ = t[p] ^ mx ^ xtime(t[p] ^ t[q])
        movf    t+p, W, A
        xorwf   t+q, W, A
        rcall   mixb
        xorwf   t+p, W, A
        movwf   POSTINC2
        endm
mix:    lfsr    2, _aes_s
        movlw   4
        movwf   m, A
mix_l:  movff   POSTINC2, t
        movff   POSTINC2, t+1
        movff   POSTINC2, t+2
        movff   POSTINC2, t+3
        movlw   4                       ; back to the column (the state is inside one page)
        subwf   FSR2L, F
        movf    t, W, A
        xorwf   t+1, W, A
        xorwf   t+2, W, A
        xorwf   t+3, W, A
        movwf   mx, A
        MIXB    0, 1
        MIXB    1, 2
        MIXB    2, 3
        MIXB    3, 0
        decfsz  m, F, A
        bra     mix_l
        return
mixb:   bcf     STATUS, C               ; W = xtime(W) ^ mx
        rlcf    WREG, W
        btfsc   STATUS, C
        xorlw   0x1b
        xorwf   mx, W, A
        return

;; --- void aes_encrypt(void): aes_s in place, under the keys at aes_rk -----
_aes_encrypt:
        SAVE2
        rcall   enc
        bra     rest2
enc:    rcall   rkp
        rcall   ark
        movlw   9
        movwf   n, A
enc_r:  rcall   sub
        rcall   shift
        rcall   mix
        rcall   ark
        decfsz  n, F, A
        bra     enc_r
        rcall   sub
        rcall   shift
        bra     ark

  ifndef WPA_NO_GTK
;; --- decryption: the straight inverse cipher, the round keys backwards ----
dec:    rcall   rkp
        movlw   high isbox
        movwf   TBLPTRH
        movlw   160
        addwf   FSR0L, F
        movlw   0
        addwfc  FSR0H, F
        rcall   ark
        movlw   9
        movwf   n, A
dec_r:  rcall   rk_back
        rcall   ishift
        rcall   sub
        rcall   ark
        rcall   mix
        rcall   mix
        rcall   mix
        decfsz  n, F, A
        bra     dec_r
        rcall   rk_back
        rcall   ishift
        rcall   sub
        bra     ark
rk_back:
        movlw   32
        subwf   FSR0L, F
        movlw   0
        subwfb  FSR0H, F
        return
ishift: rcall   shift
        rcall   shift
        bra     shift

;; --- uint8_t aes_unwrap(uint8_t n) __wparam -------------------------------
;; RFC 3394 2.2.2 in place on the 8 * (n + 1) bytes at aes_ptr, under the
;; key expanded at aes_rk: A stays in aes_s[0..7] from one block to the
;; next, R[i] goes through aes_s[8..15]. Returns 0 when A comes out as the
;; default initial value (A6 eight times); the n blocks of plaintext are
;; then at aes_ptr + 8. n up to 42 (t in one byte).
_aes_unwrap:
        movwf   un, A
        SAVE2
        mullw   6
        movff   PRODL, ut               ; t = 6n, down to 1
        movff   _aes_ptr, FSR0L
        movff   _aes_ptr+1, FSR0H
        lfsr    2, _aes_s
        movlw   8
        rcall   cp02                    ; A = C[0]
        movlw   6
        movwf   uj, A
uw_j:   movf    un, W, A                ; up = aes_ptr + 8n: R[n]
        mullw   8
        movf    PRODL, W
        addwf   _aes_ptr, W, A
        movwf   up, A
        movf    PRODH, W
        addwfc  _aes_ptr+1, W, A
        movwf   up+1, A
        movff   un, ui
uw_i:   movf    ut, W, A                ; B = AES-1(K, (A ^ t) | R[i])
        xorwf   _aes_s+7, F, A
        decf    ut, F, A
        movff   up, FSR0L
        movff   up+1, FSR0H
        lfsr    2, _aes_s+8
        movlw   8
        rcall   cp02
        rcall   dec
        clrwdt
        movff   up, FSR0L               ; A = B's first half (already there), R[i] = its second
        movff   up+1, FSR0H
        lfsr    2, _aes_s+8
        movlw   8
        rcall   cp20
        movlw   8
        subwf   up, F, A
        movlw   0
        subwfb  up+1, F, A
        decfsz  ui, F, A
        bra     uw_i
        decfsz  uj, F, A
        bra     uw_j
        lfsr    2, _aes_s
        movlw   8
        movwf   m, A
        clrf    mx, A
uw_c:   movf    POSTINC2, W
        xorlw   0xA6
        iorwf   mx, F, A
        decfsz  m, F, A
        bra     uw_c
        movf    mx, W, A
        bra     rest2
  endif

;; --- CCM -------------------------------------------------------------------
;; aes_s = the 16 bytes at FSR0; the 16 bytes at FSR0 = aes_s; aes_s ^= them.
ld_b0:  lfsr    0, _ccm_b0
ld_s:   lfsr    2, _aes_s
        movlw   16
        bra     cp02
st_x:   lfsr    0, _ccm_x
st_s:   lfsr    2, _aes_s
        movlw   16
        bra     cp20
xor_s:  lfsr    2, _aes_s
        movlw   16
        movwf   m, A
xor_l:  movf    POSTINC0, W
        xorwf   POSTINC2, F
        decfsz  m, F, A
        bra     xor_l
        return

;; --- void ccm_begin(void) ---------------------------------------------------
;; The caller filled ccm_b0[1..15] (priority, address 2, the packet number,
;; the length of the data) and ccm_aad (00 16, the 22 bytes, zeros). The MAC
;; takes B0 and the two blocks of additional data; ccm_b0 then becomes the
;; counter block, at 0.
_ccm_begin:
        SAVE2
        lfsr    0, _ccm_b0
        movlw   0x59                    ; Adata, M = 8, L = 2
        movwf   INDF0
        rcall   ld_s
        rcall   enc
        lfsr    0, _ccm_aad
        rcall   xor_s
        rcall   enc
        lfsr    0, _ccm_aad+16
        rcall   xor_s
        rcall   enc
        rcall   st_x
        lfsr    0, _ccm_b0
        movlw   1                       ; the counter blocks: L - 1
        movwf   INDF0
        movlw   16
        movwf   ci, A                   ; no keystream yet
        rcall   ctr0
        bra     rest2
ctr0:   lfsr    0, _ccm_b0+14
        clrf    POSTINC0
        clrf    INDF0
        return

;; the keystream block for byte ci, the next one when the last is used up
ccm_ks: clrwdt                          ; a 1500-byte frame is read twice: a quarter of a second
        movlw   16
        cpfseq  ci, A
        return
        clrf    ci, A
        lfsr    0, _ccm_b0+15           ; the counter, big-endian
        incf    POSTDEC0, F
        btfsc   STATUS, Z
        incf    INDF0, F
        rcall   ld_b0
        rcall   enc
        lfsr    0, ks
        bra     st_s

;; --- uint8_t ccm_dec(uint8_t c) __wparam: one byte of ciphertext in, its
;; plaintext out and into the MAC (unless ccm_nomac) ------------------------
_ccm_dec:
        movwf   cc, A
        SAVE2
        rcall   ccm_ks
        lfsr    0, ks
        movf    ci, W, A
        movf    PLUSW0, W
        xorwf   cc, F, A                ; the plaintext
        movf    cc, W, A
        bra     ccm_m
;; --- uint8_t ccm_enc(uint8_t p) __wparam: one byte of plaintext in and into
;; the MAC, its ciphertext out ----------------------------------------------
_ccm_enc:
        movwf   cc, A
        SAVE2
        rcall   ccm_ks
        lfsr    0, ks
        movf    ci, W, A
        movf    PLUSW0, W
        xorwf   cc, W, A
ccm_m:  movwf   co, A
        btfsc   _ccm_nomac, 0, A
        bra     ccm_n
        lfsr    0, _ccm_x
        movf    ci, W, A
        addwf   FSR0L, F
        movlw   0
        addwfc  FSR0H, F
        movf    cc, W, A
        xorwf   INDF0, F
ccm_n:  incf    ci, F, A
        movlw   16
        cpfseq  ci, A
        bra     ccm_o
        btfss   _ccm_nomac, 0, A
        rcall   ccm_xe
ccm_o:  movf    co, W, A
        bra     rest2
ccm_xe: lfsr    0, _ccm_x               ; X = E(X)
        rcall   ld_s
        rcall   enc
        bra     st_x

;; --- void ccm_mic(void): the last block if it is a partial one, then the
;; MAC xored with the keystream of counter 0: ccm_x[0..7] is the MIC --------
_ccm_mic:
        SAVE2
        movlw   16
        cpfseq  ci, A
        rcall   ccm_xe
        rcall   ctr0
        rcall   ld_b0
        rcall   enc
        lfsr    0, _ccm_x
        rcall   xor_s
        rcall   st_x
        bra     rest2

        end
