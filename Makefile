CC = cc
CFLAGS = -Wall -Wextra -O2
LIBS = -lX11
PRFX = /usr/local/bin

all:
	$(CC) $(CFLAGS) wws34.c -o wws34 $(LIBS)

install: all
	install -m 755 wws34 $(PRFX)/wws34

clean:
	rm -f wws34
