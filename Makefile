CC     = gcc
CFLAGS = -Wall -Wextra -g -pthread

nfsd: main.c net.c parser.c files.c
	$(CC) $(CFLAGS) -o nfsd main.c net.c parser.c files.c

clean:
	rm -f nfsd