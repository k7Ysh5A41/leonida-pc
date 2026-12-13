// Leonida PC installer. Put it in the LarpCity folder, next to larp.exe and LeonidaLoader_v0.6.elf, and run it.
// It cuts the menu files out of the loader and writes them, with the port, to mods/.
package main

import (
	"bufio"
	"crypto/sha256"
	_ "embed"
	"encoding/hex"
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"runtime"
)

//go:embed build/leonida-v06.dll
var dll []byte

//go:embed build/v06/patch.bin
var patch []byte

//go:embed build/v06/patch.json
var manifest []byte

var version = "dev" // set at build time

const (
	loaderName = "LeonidaLoader_v0.6.elf"
	loaderSHA  = "c4024da2a8e6e1958fb61c83de31e1427ddce7d9740f81f20db515cd6a8dccf0"
)

// Where the menu files sit inside the loader.
var parts = []struct {
	name      string
	off, size int
}{
	{"menu.so", 5236176, 1160984},
	{"anims.bin", 6397168, 6688629},
	{"data.bin", 13085808, 709120},
	{"spawn.bin", 13794928, 647136},
	{"lhm.bin", 14442064, 131280},
}

func install(dir string) error {
	if _, err := os.Stat(filepath.Join(dir, "larp.exe")); err != nil {
		return fmt.Errorf("larp.exe not found in %s\nPut this installer in the LarpCity folder", dir)
	}
	loader, err := os.ReadFile(filepath.Join(dir, loaderName))
	if errors.Is(err, fs.ErrNotExist) {
		return fmt.Errorf("%s not found in %s\nGet Leonida Menu v0.6 from AlexZero's Discord (https://discord.gg/xFGK9vnve6) and put the .elf from its ZIP here", loaderName, dir)
	}
	if err != nil {
		return err
	}
	if sum := sha256.Sum256(loader); hex.EncodeToString(sum[:]) != loaderSHA {
		return fmt.Errorf("%s is not the original Leonida v0.6 loader (checksum differs)\nOnly v0.6 is supported", loaderName)
	}

	mods := filepath.Join(dir, "mods")
	if err := os.MkdirAll(filepath.Join(mods, "leonida-v06"), 0o755); err != nil {
		return fmt.Errorf("cannot create %s: %w", mods, err)
	}
	write := func(name string, data []byte) error {
		if err := os.WriteFile(filepath.Join(mods, name), data, 0o644); err != nil {
			return fmt.Errorf("cannot write %s (is LarpCity still running?): %w", name, err)
		}
		return nil
	}
	for _, p := range parts {
		if err := write("leonida-v06/"+p.name, loader[p.off:p.off+p.size]); err != nil {
			return err
		}
	}
	if err := write("leonida-v06/patch.bin", patch); err != nil {
		return err
	}
	if err := write("leonida-v06/patch.json", manifest); err != nil {
		return err
	}
	return write("leonida-v06.dll", dll) // last, so LarpCity never loads it without the rest
}

func main() {
	dir := "."
	if len(os.Args) > 1 {
		dir = os.Args[1]
	} else if exe, err := os.Executable(); err == nil {
		dir = filepath.Dir(exe)
	}
	fmt.Printf("Leonida PC %s installer\n", version)
	code := 0
	if err := install(dir); err != nil {
		fmt.Println("Error:", err)
		code = 1
	} else {
		fmt.Println("Installed. Start LarpCity and press F4 in story mode.")
	}
	if runtime.GOOS == "windows" && len(os.Args) == 1 { // double-clicked: keep the window open
		fmt.Print("Press Enter to close.")
		bufio.NewReader(os.Stdin).ReadString('\n')
	}
	os.Exit(code)
}
