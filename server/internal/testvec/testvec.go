// Package testvec reads the test vector files the C code writes (common/testdata/vectors.txt
// and components/otc_audio/testdata/mix_vectors.txt), so the Go tests check against exactly
// what the firmware does.
//
// Each line is a kind followed by key=value fields; "#" starts a comment line and "=>" only
// separates inputs from expected outputs for the reader's benefit.
package testvec

import (
	"bufio"
	"encoding/hex"
	"fmt"
	"os"
	"strconv"
	"strings"
	"testing"
)

// Line is one vector.
type Line struct {
	Kind   string
	Number int // line number in the file, for messages
	Fields map[string]string
	t      testing.TB
}

// Load reads every vector of one kind from a file, failing the test if it cannot.
func Load(t testing.TB, path, kind string) []Line {
	t.Helper()
	f, err := os.Open(path)
	if err != nil {
		t.Fatalf("%v (run tools/update_vectors.sh)", err)
	}
	defer f.Close()
	var out []Line
	sc := bufio.NewScanner(f)
	sc.Buffer(make([]byte, 64*1024), 1024*1024)
	for n := 1; sc.Scan(); n++ {
		text := sc.Text()
		if text == "" || strings.HasPrefix(text, "#") {
			continue
		}
		words := strings.Fields(text)
		if words[0] != kind {
			continue
		}
		l := Line{Kind: kind, Number: n, Fields: map[string]string{}, t: t}
		for _, w := range words[1:] {
			if w == "=>" {
				continue
			}
			k, v, ok := strings.Cut(w, "=")
			if !ok {
				t.Fatalf("%s:%d: %q is not key=value", path, n, w)
			}
			l.Fields[k] = v
		}
		out = append(out, l)
	}
	if err := sc.Err(); err != nil {
		t.Fatal(err)
	}
	if len(out) == 0 {
		t.Fatalf("%s: no %q vectors", path, kind)
	}
	return out
}

func (l Line) String() string { return fmt.Sprintf("%s vector on line %d", l.Kind, l.Number) }

func (l Line) raw(key string) string {
	l.t.Helper()
	v, ok := l.Fields[key]
	if !ok {
		l.t.Fatalf("%v: no field %q", l, key)
	}
	return v
}

// Int is a decimal field.
func (l Line) Int(key string) int64 {
	l.t.Helper()
	v, err := strconv.ParseInt(l.raw(key), 10, 64)
	if err != nil {
		l.t.Fatalf("%v: %s: %v", l, key, err)
	}
	return v
}

// Uint is a decimal field that may not fit in an int64's positive range.
func (l Line) Uint(key string) uint64 {
	l.t.Helper()
	v, err := strconv.ParseUint(l.raw(key), 10, 64)
	if err != nil {
		l.t.Fatalf("%v: %s: %v", l, key, err)
	}
	return v
}

// Bool is a 0/1 field.
func (l Line) Bool(key string) bool { return l.Int(key) != 0 }

// Hex is a hex field; "-" means empty.
func (l Line) Hex(key string) []byte {
	l.t.Helper()
	v := l.raw(key)
	if v == "-" {
		return nil
	}
	b, err := hex.DecodeString(v)
	if err != nil {
		l.t.Fatalf("%v: %s: %v", l, key, err)
	}
	return b
}

// HexUint is a hex number field, e.g. a checksum.
func (l Line) HexUint(key string) uint64 {
	l.t.Helper()
	v, err := strconv.ParseUint(l.raw(key), 16, 64)
	if err != nil {
		l.t.Fatalf("%v: %s: %v", l, key, err)
	}
	return v
}

// Str is a field as written.
func (l Line) Str(key string) string {
	l.t.Helper()
	return l.raw(key)
}
