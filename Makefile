CC64      := x86_64-w64-mingw32-gcc
RC64      := x86_64-w64-mingw32-windres
CC32      := i686-w64-mingw32-gcc
RC32      := i686-w64-mingw32-windres
MAKENSIS  := makensis

CFLAGS    := -std=c11 -O2 -Wall -Wextra -Werror -s -mwindows -static-libgcc
LIBS      := -luser32 -lgdi32 -ladvapi32 -lshell32 -lole32

.PHONY: all clean installer

all: asus_fn_listener_x64.exe asus_fn_listener_x86.exe installer

atk_driver_x64.o: atk_driver.rc resource.h asus_fn.ico drivers/x64/ATK0100.INF drivers/x64/ATK0100.cat drivers/x64/ATK64AMD.sys
	$(RC64) atk_driver.rc -O coff -o $@

atk_driver_x86.o: atk_driver.rc resource.h asus_fn.ico drivers/x86/ATK0100.INF drivers/x86/ATK0100.cat drivers/x86/ATKACPI.sys
	$(RC32) atk_driver.rc -O coff -o $@

asus_fn_listener_x64.exe: asus_fn_listener.c resource.h atk_driver_x64.o
	$(CC64) $(CFLAGS) asus_fn_listener.c atk_driver_x64.o -o $@ $(LIBS)

asus_fn_listener_x86.exe: asus_fn_listener.c resource.h atk_driver_x86.o
	$(CC32) $(CFLAGS) asus_fn_listener.c atk_driver_x86.o -o $@ $(LIBS)

installer: AsusFnListenerSetup.exe

AsusFnListenerSetup.exe: installer.nsi asus_fn_listener_x64.exe asus_fn_listener_x86.exe asus_fn.ico wizard_sidebar.bmp wizard_header.bmp README.md
	$(MAKENSIS) -WX installer.nsi

clean:
	rm -f atk_driver_x64.o atk_driver_x86.o asus_fn_listener_x64.exe asus_fn_listener_x86.exe AsusFnListenerSetup.exe
