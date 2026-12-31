CC64      := x86_64-w64-mingw32-gcc
RC64      := x86_64-w64-mingw32-windres
CC32      := i686-w64-mingw32-gcc
RC32      := i686-w64-mingw32-windres

CFLAGS    := -std=c11 -O2 -Wall -Wextra -Werror -s -mwindows -static-libgcc
CORE_LIBS := -luser32 -lgdi32 -ladvapi32 -lshell32 -lole32
CFG_LIBS  := -luser32 -lgdi32
INST_LIBS := -luser32 -lgdi32 -ladvapi32 -lshell32 -lole32 -lmsimg32

.PHONY: all clean installer

all: A42ACPIPlus_Portable-x64.exe A42ACPIPlus_Portable-x86.exe installer

build:
	mkdir -p build

build/atk_driver_x64.o: atk_driver.rc resource.h a42_acpi_plus.ico drivers/x64/ATK0100.INF drivers/x64/ATK0100.cat drivers/x64/ATK64AMD.sys | build
	$(RC64) atk_driver.rc -O coff -o $@

build/atk_driver_x86.o: atk_driver.rc resource.h a42_acpi_plus.ico drivers/x86/ATK0100.INF drivers/x86/ATK0100.cat drivers/x86/ATKACPI.sys | build
	$(RC32) atk_driver.rc -O coff -o $@

A42ACPIPlus_Portable-x64.exe: a42_acpi_plus.c resource.h build/atk_driver_x64.o
	$(CC64) $(CFLAGS) a42_acpi_plus.c build/atk_driver_x64.o -o $@ $(CORE_LIBS)

A42ACPIPlus_Portable-x86.exe: a42_acpi_plus.c resource.h build/atk_driver_x86.o
	$(CC32) $(CFLAGS) a42_acpi_plus.c build/atk_driver_x86.o -o $@ $(CORE_LIBS)

build/configurator_x64.o: configurator.rc resource.h a42_acpi_plus.ico configurator.manifest | build
	$(RC64) configurator.rc -O coff -o $@

build/configurator_x86.o: configurator.rc resource.h a42_acpi_plus.ico configurator.manifest | build
	$(RC32) configurator.rc -O coff -o $@

# Installer-exclusive Configurator binaries (embedded inside A42ACPIPlus_Installer.exe)
build/A42ACPIPlus_Configurator-x64.exe: a42_acpi_plus_configurator.c resource.h build/configurator_x64.o
	$(CC64) $(CFLAGS) a42_acpi_plus_configurator.c build/configurator_x64.o -o $@ $(CFG_LIBS)

build/A42ACPIPlus_Configurator-x86.exe: a42_acpi_plus_configurator.c resource.h build/configurator_x86.o
	$(CC32) $(CFLAGS) a42_acpi_plus_configurator.c build/configurator_x86.o -o $@ $(CFG_LIBS)

build/installer_x86.o: installer.rc installer_res.h a42_acpi_plus.ico installer_hero.bmp installer.manifest \
                       A42ACPIPlus_Portable-x64.exe A42ACPIPlus_Portable-x86.exe \
                       build/A42ACPIPlus_Configurator-x64.exe build/A42ACPIPlus_Configurator-x86.exe README.md | build
	$(RC32) installer.rc -O coff -o $@

installer: A42ACPIPlus_Installer.exe

A42ACPIPlus_Installer.exe: installer.c installer_res.h build/installer_x86.o
	$(CC32) $(CFLAGS) installer.c build/installer_x86.o -o $@ $(INST_LIBS)

clean:
	rm -rf build A42ACPIPlus_Portable-x64.exe A42ACPIPlus_Portable-x86.exe A42ACPIPlus_Installer.exe
