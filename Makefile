CC64      := x86_64-w64-mingw32-gcc
RC64      := x86_64-w64-mingw32-windres
CC32      := i686-w64-mingw32-gcc
RC32      := i686-w64-mingw32-windres

CFLAGS    := -std=c11 -O2 -Wall -Wextra -Werror -s -mwindows -static-libgcc
CORE_LIBS := -luser32 -lgdi32 -ladvapi32 -lshell32 -lole32
CFG_LIBS  := -luser32 -lgdi32
INST_LIBS := -luser32 -lgdi32 -ladvapi32 -lshell32 -lole32 -lmsimg32

.PHONY: all clean installer

all: a42_acpi_plus_x64.exe a42_acpi_plus_x86.exe \
     a42_acpi_plus_configurator_x64.exe a42_acpi_plus_configurator_x86.exe \
     installer

atk_driver_x64.o: atk_driver.rc resource.h a42_acpi_plus.ico drivers/x64/ATK0100.INF drivers/x64/ATK0100.cat drivers/x64/ATK64AMD.sys
	$(RC64) atk_driver.rc -O coff -o $@

atk_driver_x86.o: atk_driver.rc resource.h a42_acpi_plus.ico drivers/x86/ATK0100.INF drivers/x86/ATK0100.cat drivers/x86/ATKACPI.sys
	$(RC32) atk_driver.rc -O coff -o $@

a42_acpi_plus_x64.exe: a42_acpi_plus.c resource.h atk_driver_x64.o
	$(CC64) $(CFLAGS) a42_acpi_plus.c atk_driver_x64.o -o $@ $(CORE_LIBS)

a42_acpi_plus_x86.exe: a42_acpi_plus.c resource.h atk_driver_x86.o
	$(CC32) $(CFLAGS) a42_acpi_plus.c atk_driver_x86.o -o $@ $(CORE_LIBS)

configurator_x64.o: configurator.rc resource.h a42_acpi_plus.ico configurator.manifest
	$(RC64) configurator.rc -O coff -o $@

configurator_x86.o: configurator.rc resource.h a42_acpi_plus.ico configurator.manifest
	$(RC32) configurator.rc -O coff -o $@

a42_acpi_plus_configurator_x64.exe: a42_acpi_plus_configurator.c resource.h configurator_x64.o
	$(CC64) $(CFLAGS) a42_acpi_plus_configurator.c configurator_x64.o -o $@ $(CFG_LIBS)

a42_acpi_plus_configurator_x86.exe: a42_acpi_plus_configurator.c resource.h configurator_x86.o
	$(CC32) $(CFLAGS) a42_acpi_plus_configurator.c configurator_x86.o -o $@ $(CFG_LIBS)

installer_x86.o: installer.rc installer_res.h a42_acpi_plus.ico installer_hero.bmp installer.manifest \
                 a42_acpi_plus_x64.exe a42_acpi_plus_x86.exe \
                 a42_acpi_plus_configurator_x64.exe a42_acpi_plus_configurator_x86.exe README.md
	$(RC32) installer.rc -O coff -o $@

installer: A42AcpiPlusSetup.exe

A42AcpiPlusSetup.exe: installer.c installer_res.h installer_x86.o
	$(CC32) $(CFLAGS) installer.c installer_x86.o -o $@ $(INST_LIBS)

clean:
	rm -f atk_driver_x64.o atk_driver_x86.o configurator_x64.o configurator_x86.o installer_x86.o \
	      a42_acpi_plus_x64.exe a42_acpi_plus_x86.exe \
	      a42_acpi_plus_configurator_x64.exe a42_acpi_plus_configurator_x86.exe \
	      A42AcpiPlusSetup.exe
