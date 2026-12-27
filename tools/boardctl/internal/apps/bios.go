package apps

import (
	"crypto/sha256"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"os"
	"time"

	"github.com/i-melnichenko/8088-homebrew-computer/tools/boardctl/internal/client"
	"github.com/i-melnichenko/8088-homebrew-computer/tools/boardctl/internal/protocol"
)

const defaultBIOSWriteTimeout = 10 * time.Second
const biosWriteBlockSize = 64 // aligned AT28C256 pages; below the wire limit

type biosReadOptions struct {
	output   string
	expected []byte
}

type biosWriteOptions struct {
	data       []byte
	resetAfter bool
	timeout    time.Duration
	log        io.Writer // nil for no messages
}

func validateBIOSImage(data []byte) error {
	if len(data) != protocol.BIOSImageSize {
		return fmt.Errorf("BIOS image must be exactly %d bytes, including padding and reset vector", protocol.BIOSImageSize)
	}
	return nil
}

func validateBIOSRange(address uint32, size int) error {
	if size <= 0 || address < protocol.BIOSAddress ||
		uint64(address)+uint64(size) > protocol.BIOSAddress+protocol.BIOSImageSize {
		return errors.New("BIOS range must lie entirely in EEPROM 0xf8000..0xfffff")
	}
	return nil
}

func readBIOSFile(path string) ([]byte, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, fmt.Errorf("read BIOS file: %w", err)
	}
	return data, validateBIOSImage(data)
}

func checkStatusReply(frame protocol.Frame, err error) error {
	if err := checkResponse(frame, err); err != nil {
		return err
	}
	if len(frame.Data) != 1 {
		return errors.New("invalid status-only BIOS response")
	}
	return nil
}

func enterBIOSFlasherMode(c *client.Client) error {
	if err := checkStatusReply(c.Transact(protocol.Frame{Command: protocol.BIOSFlasherMode})); err != nil {
		return fmt.Errorf("enter EEPROM mode: %w", err)
	}
	return nil
}

// prepareBIOSFlasherMode enters the updater and reports whether it was already
// active. Only the updater answers BIOS_READ, so a probe tells the two apart.
func prepareBIOSFlasherMode(c *client.Client) (bool, error) {
	request := make([]byte, 6)
	binary.LittleEndian.PutUint32(request, protocol.BIOSAddress)
	binary.LittleEndian.PutUint16(request[4:], 1)
	response, err := c.Transact(protocol.Frame{Command: protocol.BIOSRead, Data: request})
	if err != nil {
		return false, fmt.Errorf("check EEPROM mode: %w", err)
	}
	if len(response.Data) == 2 && response.Data[0] == 0 {
		return true, nil
	}
	if len(response.Data) == 1 && response.Data[0] == 17 {
		return false, enterBIOSFlasherMode(c)
	}
	if err := checkResponse(response, nil); err != nil {
		return false, fmt.Errorf("check EEPROM mode: %w", err)
	}
	return false, errors.New("invalid EEPROM mode probe response")
}

func readEEPROM(c *client.Client) ([]byte, error) {
	data := make([]byte, 0, protocol.BIOSImageSize)
	for len(data) < protocol.BIOSImageSize {
		n := min(protocol.MaxBIOSReadLength, protocol.BIOSImageSize-len(data))
		payload := make([]byte, 6)
		address := uint32(protocol.BIOSAddress + len(data))
		if err := validateBIOSRange(address, n); err != nil {
			return nil, err
		}
		binary.LittleEndian.PutUint32(payload, address)
		binary.LittleEndian.PutUint16(payload[4:], uint16(n))
		response, err := c.Transact(protocol.Frame{Command: protocol.BIOSRead, Data: payload})
		if err := checkResponse(response, err); err != nil {
			return nil, fmt.Errorf("read EEPROM at %#x: %w", address, err)
		}
		if len(response.Data) != n+1 {
			return nil, fmt.Errorf("invalid EEPROM response at %#x: got %d bytes, expected %d", address, len(response.Data)-1, n)
		}
		data = append(data, response.Data[1:]...)
	}
	return data, nil
}

func verifyBIOS(data, expected []byte) error {
	actualHash, expectedHash := sha256.Sum256(data), sha256.Sum256(expected)
	if actualHash != expectedHash {
		return fmt.Errorf("EEPROM SHA-256 mismatch: PC=%x EEPROM=%x", expectedHash, actualHash)
	}
	return nil
}

func readBIOS(c *client.Client, options biosReadOptions) ([]byte, error) {
	if options.expected != nil {
		if err := validateBIOSImage(options.expected); err != nil {
			return nil, err
		}
	}
	if _, err := prepareBIOSFlasherMode(c); err != nil {
		return nil, err
	}
	data, err := readEEPROM(c)
	if err != nil {
		return nil, err
	}
	if options.expected != nil {
		if err := verifyBIOS(data, options.expected); err != nil {
			return nil, err
		}
	}
	if options.output != "" {
		file, err := os.OpenFile(options.output, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
		if err != nil {
			return nil, fmt.Errorf("create BIOS output: %w", err)
		}
		_, writeErr := file.Write(data)
		if err := errors.Join(writeErr, file.Close()); err != nil {
			return nil, fmt.Errorf("save BIOS output: %w", err)
		}
	}
	return data, nil
}

func sendBIOSBlock(c *client.Client, options biosWriteOptions, offset int) (protocol.Frame, error) {
	n := min(biosWriteBlockSize, len(options.data)-offset)
	address := uint32(protocol.BIOSAddress + offset)
	if err := validateBIOSRange(address, n); err != nil {
		return protocol.Frame{}, err
	}
	payload := make([]byte, 4+n)
	binary.LittleEndian.PutUint32(payload, address)
	copy(payload[4:], options.data[offset:offset+n])
	return c.TransactTimeout(protocol.Frame{Command: protocol.BIOSWrite, Data: payload}, options.timeout)
}

func biosBlockError(offset int, err error) error {
	return fmt.Errorf("flash EEPROM at %#x: %w; keep power on and run bios-write again", protocol.BIOSAddress+offset, err)
}

// resumeBIOSWrite finds the block at which an active updater continues. It
// accepts the block after the last one written, an exact repeat of the last
// one and, once the EEPROM is complete, the first one. Any other block returns
// status 18 and leaves the EEPROM unchanged.
func resumeBIOSWrite(c *client.Client, options biosWriteOptions) (int, error) {
	retried := false
	for offset := 0; offset < len(options.data); {
		response, err := sendBIOSBlock(c, options, offset)
		if err == nil && len(response.Data) == 1 {
			// The updater ignores a restart and a repeated failed block if their
			// sequence number equals the last one. A second request differs.
			status := response.Data[0]
			if !retried && (status == 19 || status == 18 && offset == 0) {
				retried = true
				continue
			}
			if status == 18 {
				offset += biosWriteBlockSize
				retried = false
				continue
			}
		}
		if err := checkStatusReply(response, err); err != nil {
			return 0, biosBlockError(offset, err)
		}
		return offset, nil
	}
	return 0, errors.New("the interrupted write does not continue with this file; keep power on and run bios-write with the original one")
}

func writeBIOS(c *client.Client, options biosWriteOptions, progress func(int, int)) error {
	if err := validateBIOSImage(options.data); err != nil {
		return err
	}
	if options.timeout <= 0 {
		return errors.New("BIOS flash timeout must be positive")
	}
	active, err := prepareBIOSFlasherMode(c)
	if err != nil {
		return err
	}
	start := 0
	if active {
		if options.log != nil {
			fmt.Fprintln(options.log, "boardctl: EEPROM mode is already active; looking for the next block")
		}
		if start, err = resumeBIOSWrite(c, options); err != nil {
			return err
		}
	}
	for {
		// The first block of a resumed write is repeated, which has no effect.
		for offset := start; offset < len(options.data); {
			if err := checkStatusReply(sendBIOSBlock(c, options, offset)); err != nil {
				return biosBlockError(offset, err)
			}
			offset = min(offset+biosWriteBlockSize, len(options.data))
			if progress != nil {
				progress(offset, len(options.data))
			}
		}
		readback, err := readEEPROM(c)
		if err != nil {
			return fmt.Errorf("verify EEPROM: %w; RESET was not sent", err)
		}
		err = verifyBIOS(readback, options.data)
		if err == nil {
			break
		}
		if start == 0 {
			return fmt.Errorf("%w; RESET was not sent", err)
		}
		// The interrupted write had another image. Its blocks can be replaced
		// now that the updater has received a complete one.
		start = 0
	}
	if options.resetAfter {
		if err := checkStatusReply(c.Transact(protocol.Frame{Command: protocol.Reset})); err != nil {
			return fmt.Errorf("reset after EEPROM verification: %w", err)
		}
	}
	return nil
}
