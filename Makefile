CFLAGS ?= -O2 -Wall -Wextra -std=c11
PREFIX ?= /usr/local

battop: battop.c
	$(CC) $(CFLAGS) -o $@ $< -framework IOKit -framework CoreFoundation

install: battop
	install -d $(PREFIX)/bin
	install -m 755 battop $(PREFIX)/bin/battop

clean:
	rm -f battop

.PHONY: install clean
