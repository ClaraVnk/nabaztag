# nabv1-card: the v1 emulator with the replacement card's logic in its slot.
#
#   make                 build ./nabv1-card (and the emulator's hex)
#   ./nabv1-card --hex ../../emulator/v1/nabaztag.hex --seconds 30 --warren 127.0.0.1 --port80 8080
#
# The emulator's own sources, its Prism model (prism.c) left out; see
# card-emu.c for what is modelled around the card.
EMU = ../../emulator/v1
CFLAGS ?= -std=c11 -D_DEFAULT_SOURCE -O2 -Wall -Wextra
SRC = $(EMU)/pic18.c $(EMU)/board.c $(EMU)/spi.c $(EMU)/ears.c $(EMU)/net.c $(EMU)/buslog.c \
      $(EMU)/main.c ../../emulator/src/gw.c card-emu.c ../card/card.c

nabv1-card: $(SRC) $(EMU)/*.h ../card/card.h
	$(CC) $(CFLAGS) -I$(EMU) -I$(EMU)/shim -o $@ $(SRC)

clean:
	rm -f nabv1-card

.PHONY: clean
