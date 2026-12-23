CC = cc
CFLAGS = -Wall -Wextra -O2
LIBS = -lX11
BINDIR = /usr/local/bin

all:
	$(CC) $(CFLAGS) wws34.c -o wws34 $(LIBS)

install: all
	mkdir -p $(BINDIR)
	cp -f wws34 $(BINDIR)
	chmod 755 $(BINDIR)/wws34

clean:
	rm -f wws34
