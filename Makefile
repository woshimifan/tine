.POSIX:
.PHONY: all install uninstall clean

CC = cc
PREFIX = /usr/local
CFLAGS = -Wall
LDLIBS = -lX11

all: tine
tine: tine.c
install: all
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	cp -f tine $(DESTDIR)$(PREFIX)/bin
	cp -f tinectl $(DESTDIR)$(PREFIX)/bin
uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/tine
	rm -f $(DESTDIR)$(PREFIX)/bin/tinectl
clean:
	rm -f tine

