CC     = gcc
CFLAGS = -Wall -Wextra -g -pthread

nfsd: main.c net.c parser.c stubs.c
	$(CC) $(CFLAGS) -o nfsd main.c net.c parser.c stubs.c

clean:
	rm -f nfsd