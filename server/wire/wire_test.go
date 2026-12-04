package wire

import (
	"bytes"
	"testing"

	"opentheatrecomms/server/protocol"
)

func TestLimitsMatchTheAir(t *testing.T) {
	if MaxAudio != protocol.AudioMaxBytes || MaxEntries != protocol.MaxSlots {
		t.Fatalf("wire limits %d/%d, air %d/%d", MaxAudio, MaxEntries, protocol.AudioMaxBytes, protocol.MaxSlots)
	}
	if MaxBytes > 1400 {
		t.Fatalf("a full datagram is %d bytes: over a safe MTU", MaxBytes)
	}
}

func TestUpRoundTrip(t *testing.T) {
	h := Header{NetID: 0x1234, CellID: 3, Frame: 0xfffffff0}
	ups := []Up{
		{PackID: 1, Keys: 0x5, Calls: 0x1, Battery: 87, Charging: true, RSSI: -71, Levels: [4]uint8{0, 15, 7, 9},
			LevelsKnown: true, Audio: []byte{1, 2, 3}},
		{PackID: 254, Reply: true, Battery: 0, RSSI: 5},
		{PackID: 7, Keys: 0xF, Battery: 100, RSSI: -128, Audio: bytes.Repeat([]byte{0xAA}, MaxAudio)},
	}
	b, err := AppendUp(nil, h, ups)
	if err != nil {
		t.Fatal(err)
	}
	gh, got, err := ParseUp(b, nil)
	if err != nil || gh.Type != TypeUp || gh.NetID != h.NetID || gh.CellID != 3 || gh.Frame != h.Frame {
		t.Fatalf("header %+v err %v", gh, err)
	}
	if len(got) != len(ups) {
		t.Fatalf("%d entries", len(got))
	}
	for i := range ups {
		w, g := ups[i], got[i]
		if w.PackID != g.PackID || w.Keys != g.Keys || w.Reply != g.Reply || w.Calls != g.Calls ||
			w.Battery != g.Battery || w.Charging != g.Charging || w.RSSI != g.RSSI || w.Levels != g.Levels || w.LevelsKnown != g.LevelsKnown ||
			!bytes.Equal(w.Audio, g.Audio) {
			t.Errorf("entry %d: %+v, want %+v", i, g, w)
		}
	}
}

func TestDownRoundTrip(t *testing.T) {
	h := Header{NetID: 9, CellID: 1, Frame: 42}
	downs := []Down{
		{PackID: 2, Call: true, CallerID: 5, CallKeys: 0x2, Activity: 0x3, Talkers: [4]uint8{5, 0, 254, 1},
			Audio: []byte{9, 8}},
		{PackID: 5},
	}
	b, err := AppendDown(nil, h, downs)
	if err != nil {
		t.Fatal(err)
	}
	gh, got, err := ParseDown(b, nil)
	if err != nil || gh.Type != TypeDown || gh.Frame != 42 || len(got) != 2 {
		t.Fatalf("%+v %d %v", gh, len(got), err)
	}
	if g := got[0]; !g.Call || g.CallerID != 5 || g.CallKeys != 2 || g.Activity != 3 || g.Talkers != [4]uint8{5, 0, 254, 1} ||
		!bytes.Equal(g.Audio, []byte{9, 8}) {
		t.Errorf("%+v", g)
	}
	if got[1].Audio != nil || got[1].Call {
		t.Errorf("%+v", got[1])
	}
}

func TestRefuses(t *testing.T) {
	if _, err := AppendUp(nil, Header{}, []Up{{PackID: 0}}); err == nil {
		t.Error("pack 0 encoded")
	}
	if _, err := AppendUp(nil, Header{}, []Up{{PackID: 1, Audio: make([]byte, MaxAudio+1)}}); err == nil {
		t.Error("oversized audio encoded")
	}
	if _, err := AppendUp(nil, Header{}, []Up{{PackID: 1, Levels: [4]uint8{16}}}); err == nil {
		t.Error("level 16 encoded")
	}
	good, _ := AppendUp(nil, Header{Frame: 1}, []Up{{PackID: 1, Audio: []byte{1, 2}}})
	if _, _, err := ParseDown(good, nil); err == nil {
		t.Error("an Up parsed as a Down")
	}
	for cut := 0; cut < len(good); cut++ {
		if _, _, err := ParseUp(good[:cut], nil); err == nil {
			t.Errorf("cut at %d parsed", cut)
		}
	}
	if _, _, err := ParseUp(append(append([]byte{}, good...), 0), nil); err == nil {
		t.Error("trailing byte parsed")
	}
}

func TestRoster(t *testing.T) {
	ms := []Member{{PackID: 1, UID: [6]byte{0x84, 0xc7, 0xbb, 0x60, 0x07, 0x4c}}, {PackID: 12}}
	b, err := AppendRoster(nil, Header{NetID: 3, CellID: 2, Frame: 77}, ms)
	if err != nil {
		t.Fatal(err)
	}
	h, got, err := ParseRoster(b, nil)
	if err != nil || h.Type != TypeRoster || h.CellID != 2 || len(got) != 2 || got[0] != ms[0] || got[1] != ms[1] {
		t.Fatalf("%+v %+v %v", h, got, err)
	}
	if _, _, err := ParseUp(b, nil); err == nil {
		t.Error("a roster parsed as an Up")
	}
	if _, _, err := ParseRoster(b[:len(b)-1], nil); err == nil {
		t.Error("a short roster parsed")
	}
}

func TestConfig(t *testing.T) {
	odd := protocol.DefaultKeyProfile
	odd[1] = protocol.KeyProfile{Channel: 15, Listen: true} // listen only
	odd[2] = protocol.KeyProfile{Channel: 4, Talk: true}    // talk only
	odd[3] = protocol.KeyProfile{Channel: 9}                // no channel
	sts := []Setting{{PackID: 1, Keys: odd, Name: "DSM"}, {PackID: 9, Keys: protocol.DefaultKeyProfile, Name: ""},
		{PackID: 254, Name: "FLY L 123456"}}
	b, err := AppendConfig(nil, Header{NetID: 3, CellID: 2, Frame: 5}, sts)
	if err != nil {
		t.Fatal(err)
	}
	if want := HdrBytes + 3*ConfigEntry + 3 + 0 + 12; len(b) != want {
		t.Errorf("%d bytes, want %d", len(b), want)
	}
	if e := b[HdrBytes:]; e[0] != 1 || !bytes.Equal(e[1:5], []byte{0x30, 0x2f, 0x14, 0x09}) || e[5] != 3 {
		t.Errorf("first entry % x", e[:ConfigEntry])
	}
	h, got, err := ParseConfig(b, nil)
	if err != nil || h.Type != TypeConfig || len(got) != 3 || got[0] != sts[0] || got[1] != sts[1] || got[2] != sts[2] {
		t.Fatalf("%+v %+v %v", h, got, err)
	}
	for _, bad := range []string{"thirteen char", "tab\there", "caf\u00e9"} {
		if _, err := AppendConfig(nil, Header{}, []Setting{{PackID: 1, Name: bad}}); err == nil {
			t.Errorf("name %q encoded", bad)
		}
	}
	far := protocol.DefaultKeyProfile
	far[0].Channel = protocol.Channels
	if _, err := AppendConfig(nil, Header{}, []Setting{{PackID: 1, Keys: far}}); err == nil {
		t.Error("channel 17 encoded")
	}
	for i := 1; i < 5; i++ { // a reserved bit in any key's byte
		c := bytes.Clone(b)
		c[HdrBytes+i] |= 0x40
		if _, _, err := ParseConfig(c, nil); err == nil {
			t.Errorf("reserved bit in key %d parsed", i)
		}
	}
	if _, _, err := ParseConfig(b[:len(b)-1], nil); err == nil {
		t.Error("a short Config parsed")
	}
}

func FuzzParse(f *testing.F) {
	good, _ := AppendUp(nil, Header{Frame: 1}, []Up{{PackID: 1, Keys: 1, Audio: []byte{1, 2}}})
	f.Add(good)
	down, _ := AppendDown(nil, Header{Frame: 2}, []Down{{PackID: 3, Audio: []byte{4}}})
	f.Add(down)
	config, _ := AppendConfig(nil, Header{Frame: 3}, []Setting{{PackID: 4, Keys: protocol.DefaultKeyProfile, Name: "DSM"}})
	f.Add(config)
	f.Fuzz(func(t *testing.T, b []byte) {
		if h, ups, err := ParseUp(b, nil); err == nil {
			again, err := AppendUp(nil, h, ups)
			if err != nil || !bytes.Equal(again, b) {
				t.Fatalf("Up did not round-trip: %v", err)
			}
		}
		if h, sts, err := ParseConfig(b, nil); err == nil {
			again, err := AppendConfig(nil, h, sts)
			if err != nil || !bytes.Equal(again, b) {
				t.Fatalf("Config did not round-trip: %v", err)
			}
		}
		if h, ms, err := ParseRoster(b, nil); err == nil {
			again, err := AppendRoster(nil, h, ms)
			if err != nil || !bytes.Equal(again, b) {
				t.Fatalf("Roster did not round-trip: %v", err)
			}
		}
		if h, downs, err := ParseDown(b, nil); err == nil {
			again, err := AppendDown(nil, h, downs)
			if err != nil || !bytes.Equal(again, b) {
				t.Fatalf("Down did not round-trip: %v", err)
			}
		}
	})
}
