CC ?= x86_64-linux-gnu-gcc
LD ?= ld
CFLAGS := -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -mno-red-zone -m64 -O2 -Wall -Wextra -I.
LDFLAGS := -nostdlib -static -T linker_user.ld -z max-page-size=0x1000 -z noexecstack

all: bin/hello.elf bin/filecat.elf bin/doom_demo.elf

bin/crt0.o: crt0.S
	@mkdir -p bin
	$(CC) -ffreestanding -fno-pic -fno-pie -m64 -c crt0.S -o bin/crt0.o

bin/syscalls.o: newlib_syscalls/syscalls.c user_syscall.h
	@mkdir -p bin
	$(CC) $(CFLAGS) -c newlib_syscalls/syscalls.c -o bin/syscalls.o

bin/minilibc.o: newlib_syscalls/minilibc.c user_syscall.h
	@mkdir -p bin
	$(CC) $(CFLAGS) -c newlib_syscalls/minilibc.c -o bin/minilibc.o

bin/hello.elf: bin/crt0.o hello.c user_syscall.h linker_user.ld
	$(CC) $(CFLAGS) -c hello.c -o bin/hello.o
	$(LD) $(LDFLAGS) -o bin/hello.elf bin/crt0.o bin/hello.o

bin/filecat.elf: bin/crt0.o filecat.c user_syscall.h linker_user.ld
	$(CC) $(CFLAGS) -c filecat.c -o bin/filecat.o
	$(LD) $(LDFLAGS) -o bin/filecat.elf bin/crt0.o bin/filecat.o

bin/doom_demo.elf: bin/crt0.o bin/syscalls.o bin/minilibc.o doom/doomgeneric_goros.c doom/doom_demo.c user_syscall.h linker_user.ld
	$(CC) $(CFLAGS) -c doom/doomgeneric_goros.c -o bin/doomgeneric_goros.o
	$(CC) $(CFLAGS) -c doom/doom_demo.c -o bin/doom_demo.o
	$(LD) $(LDFLAGS) -o bin/doom_demo.elf bin/crt0.o bin/syscalls.o bin/minilibc.o bin/doomgeneric_goros.o bin/doom_demo.o

clean:
	rm -rf bin

.PHONY: all clean
