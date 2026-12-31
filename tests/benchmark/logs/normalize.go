package main

import (
	"bytes"
	"log"
	"os"
)

func main() {
	raw, err := os.ReadFile("events.log")
	if err != nil {
		log.Fatal(err)
	}
	for i, c := range raw {
		if c >= 'A' && c <= 'Z' {
			raw[i] = c + ('a' - 'A')
		}
	}
	lines := bytes.ReplaceAll(raw, []byte("\r\n"), []byte("\n"))
	out := bytes.ReplaceAll(lines, []byte("service=api-gateway"), []byte("service=edge"))
	if err := os.WriteFile("normalized.log", out, 0644); err != nil {
		log.Fatal(err)
	}
}
