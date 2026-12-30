package apps

import (
	"fmt"
	"os"
	"syscall"
	"testing"
	"unsafe"
)

func TestOpenSerialResetsLinuxLineSettings(t *testing.T) {
	master, err := os.OpenFile("/dev/ptmx", os.O_RDWR|syscall.O_NOCTTY, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer master.Close()
	ioctl := func(file *os.File, request uintptr, arg unsafe.Pointer) {
		t.Helper()
		if _, _, errno := syscall.Syscall(syscall.SYS_IOCTL, file.Fd(), request, uintptr(arg)); errno != 0 {
			t.Fatal(errno)
		}
	}
	var unlock, number uint32
	ioctl(master, syscall.TIOCSPTLCK, unsafe.Pointer(&unlock))
	ioctl(master, syscall.TIOCGPTN, unsafe.Pointer(&number))
	name := fmt.Sprintf("/dev/pts/%d", number)
	slave, err := os.OpenFile(name, os.O_RDWR|syscall.O_NOCTTY, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer slave.Close()

	// Simulate a previous client using two stop bits and RTS/CTS.
	const crtscts = 0x80000000 // Linux CRTSCTS is missing from syscall.
	const inherited = syscall.CSTOPB | crtscts
	var settings syscall.Termios
	ioctl(slave, syscall.TCGETS, unsafe.Pointer(&settings))
	settings.Cflag |= inherited
	ioctl(slave, syscall.TCSETS, unsafe.Pointer(&settings))
	ioctl(slave, syscall.TCGETS, unsafe.Pointer(&settings))
	if settings.Cflag&inherited != inherited {
		t.Fatal("PTY did not retain the initial line settings")
	}

	port, err := openSerial(name)
	if err != nil {
		t.Fatal(err)
	}
	defer port.Close()
	ioctl(slave, syscall.TCGETS, unsafe.Pointer(&settings))
	if settings.Cflag&(syscall.CSIZE|syscall.PARENB|inherited) != syscall.CS8 {
		t.Fatalf("want 8N1 without RTS/CTS, got cflag %#x", settings.Cflag)
	}
}
