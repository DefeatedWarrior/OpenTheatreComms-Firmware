package engine

import (
	"math"
	"testing"

	"opentheatrecomms/server/mix"
	"opentheatrecomms/server/opus"
	"opentheatrecomms/server/protocol"
	"opentheatrecomms/server/wire"
)

// What the packs encode with (docs/ARCHITECTURE.md, "Codec settings").
var packCfg = opus.Config{Bitrate: 24000, Complexity: 1, FEC: true, ExpectedLossPct: 10, VBR: true,
	MaxFrameBytes: opus.MaxBytes, AudioHz: 6000}

func TestCodecFitsTheSlot(t *testing.T) {
	if opus.MaxBytes != protocol.AudioMaxBytes || wire.MaxAudio != protocol.AudioMaxBytes {
		t.Fatalf("opus %d, wire %d, air %d bytes", opus.MaxBytes, wire.MaxAudio, protocol.AudioMaxBytes)
	}
}

// A simulated pack: a tone of its own on whatever keys it holds.
type talker struct {
	id    uint8
	hz    float64
	enc   *opus.Encoder
	dec   *opus.Decoder
	phase float64
}

func newTalker(t *testing.T, id uint8, hz float64) *talker {
	enc, err := opus.NewEncoder(packCfg)
	if err != nil {
		t.Fatal(err)
	}
	dec, err := opus.NewDecoder()
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { enc.Close(); dec.Close() })
	return &talker{id: id, hz: hz, enc: enc, dec: dec}
}

func (k *talker) up(keys uint8, talking bool) wire.Up {
	u := wire.Up{PackID: k.id, Keys: keys, Battery: 80, RSSI: -60}
	if talking {
		var pcm [opus.FrameSamples]int16
		for i := range pcm {
			pcm[i] = int16(8000 * math.Sin(k.phase))
			k.phase += 2 * math.Pi * k.hz / opus.SampleRate
		}
		buf := make([]byte, opus.MaxBytes)
		n, err := k.enc.Encode(pcm[:], buf)
		if err != nil {
			panic(err)
		}
		u.Audio = buf[:n]
	}
	return u
}

// level: the downlink's audio decoded, RMS.
func (k *talker) level(t *testing.T, d wire.Down) float64 {
	var pcm [opus.FrameSamples]int16
	if d.Audio == nil {
		return 0
	}
	if err := k.dec.Decode(d.Audio, pcm[:]); err != nil {
		t.Fatal(err)
	}
	var e float64
	for _, v := range pcm {
		e += float64(v) * float64(v)
	}
	return math.Sqrt(e / opus.FrameSamples)
}

func find(downs []wire.Down, id uint8) wire.Down {
	for _, d := range downs {
		if d.PackID == id {
			return d
		}
	}
	return wire.Down{}
}

func run(t *testing.T, e *Engine, n uint32, ups ...wire.Up) []wire.Down {
	out, err := e.Frame(n, map[uint8][]wire.Up{1: ups})
	if err != nil {
		t.Fatal(err)
	}
	return out[1]
}

// Pack 1 talks on key 1: packs 2 and 3 hear it, pack 1 does not hear itself, and keys light.
func TestMixMinusAndActivity(t *testing.T) {
	e := New(opus.Config{})
	defer e.Close()
	a, b, c := newTalker(t, 1, 440), newTalker(t, 2, 660), newTalker(t, 3, 880)
	var downs []wire.Down
	for n := uint32(0); n < 20; n++ {
		downs = run(t, e, n, a.up(0x1, true), b.up(0, false), c.up(0, false))
		lb, lc := b.level(t, find(downs, 2)), c.level(t, find(downs, 3)) // decoded every frame, as a pack does
		if n < 8 {
			continue // let the codecs settle
		}
		if lb < 800 || lc < 800 {
			t.Fatalf("frame %d: packs 2 and 3 hear %.0f and %.0f", n, lb, lc)
		}
		if find(downs, 1).Audio != nil {
			t.Fatalf("frame %d: pack 1 hears itself", n)
		}
	}
	if d := find(downs, 2); d.Activity != 0x1 || d.Talkers != [4]uint8{1, 0, 0, 0} {
		t.Errorf("pack 2 activity %x talkers %v, want 1 and pack 1 on key 1", d.Activity, d.Talkers)
	}
	if d := find(downs, 1); d.Talkers != [4]uint8{} {
		t.Errorf("pack 1 talkers %v: it is not told about itself", d.Talkers)
	}
	if d := find(downs, 1); d.Activity != 0 {
		t.Errorf("pack 1 activity %x: its own talking should not light it", d.Activity)
	}
	// Pack 3 starts on the same channel later: pack 2 still sees pack 1, who started first.
	for n := uint32(20); n < 25; n++ {
		downs = run(t, e, n, a.up(0x1, true), b.up(0, false), c.up(0x1, true))
	}
	if d := find(downs, 2); d.Talkers[0] != 1 {
		t.Errorf("pack 2 sees pack %d on key 1, want pack 1 who started first", d.Talkers[0])
	}
	if d := find(downs, 1); d.Talkers[0] != 3 {
		t.Errorf("pack 1 sees pack %d on key 1, want pack 3", d.Talkers[0])
	}
}

// A listen level of 0 on the key turns that channel off; another channel is not heard at all.
func TestLevelsAndChannels(t *testing.T) {
	e := New(opus.Config{})
	defer e.Close()
	a, b := newTalker(t, 1, 440), newTalker(t, 2, 660)
	run(t, e, 0, a.up(0, false), b.up(0, false))
	quiet := b.up(0, false)
	quiet.Levels, quiet.LevelsKnown = [4]uint8{0, 10, 10, 10}, true
	for n := uint32(1); n < 10; n++ {
		if d := find(run(t, e, n, a.up(0x1, true), quiet), 2); d.Audio != nil {
			t.Fatalf("frame %d: heard with its level at 0", n)
		}
	}
	// Levels the base does not know yet leave the last ones in force.
	unknown := b.up(0, false)
	if d := find(run(t, e, 10, a.up(0x1, true), unknown), 2); d.Audio != nil {
		t.Fatal("unknown levels were taken as zeros, then as something else")
	}
	p := DefaultProfile
	p[1] = KeyProfile{Channel: 9, Talk: true, Listen: true}
	e.SetProfile(PackKey{1, 2}, p)
	loud := b.up(0, false)
	loud.Levels, loud.LevelsKnown = [4]uint8{10, 10, 10, 10}, true
	// Pack 1 talks on key 2 = channel 1, which pack 2 no longer listens to.
	for n := uint32(11); n < 20; n++ {
		if d := find(run(t, e, n, a.up(0x2, true), loud), 2); d.Audio != nil || d.Activity != 0 {
			t.Fatalf("frame %d: heard a channel it does not listen to", n)
		}
	}
}

// A call reaches the packs on that key's channel; Reply then talks privately to the caller.
func TestCallAndReply(t *testing.T) {
	e := New(opus.Config{})
	defer e.Close()
	a, b, c := newTalker(t, 1, 440), newTalker(t, 2, 660), newTalker(t, 3, 880)
	// Pack 3 listens to nothing pack 1 calls on.
	p3 := Profile{{Channel: 4, Talk: true, Listen: true}, {Channel: 5, Talk: true, Listen: true},
		{Channel: 6, Talk: true, Listen: true}, {Channel: 7, Talk: true, Listen: true}}
	run(t, e, 0, a.up(0, false), b.up(0, false), c.up(0, false))
	e.SetProfile(PackKey{1, 3}, p3)
	ua := a.up(0, false)
	ua.Calls = 0x2
	downs := run(t, e, 1, ua, b.up(0, false), c.up(0, false))
	if d := find(downs, 2); !d.Call || d.CallerID != 1 || d.CallKeys != 0x2 {
		t.Fatalf("pack 2: %+v", d)
	}
	if find(downs, 3).Call || find(downs, 1).Call {
		t.Fatal("the call reached a pack not on that channel, or the caller")
	}
	// Pack 2 replies with no key open: only pack 1 hears it. The caller gets audio every frame,
	// and its level is taken over the whole reply: on a steady tone the codecs change mode
	// around frame 27 and one frame comes out quiet (below 800 with Linux's x86 libopus).
	var energy float64
	var frames int
	for n := uint32(2); n < 2+callHoldFrames+2; n++ {
		ub := b.up(0, true)
		ub.Reply = true
		downs = run(t, e, n, a.up(0, false), ub, c.up(0, false))
		la := a.level(t, find(downs, 1))
		if n < 9 {
			continue
		}
		if find(downs, 1).Audio == nil {
			t.Fatalf("frame %d: the caller does not hear the reply", n)
		}
		energy += la * la
		frames++
		if find(downs, 3).Audio != nil {
			t.Fatalf("frame %d: a third pack hears a private reply", n)
		}
	}
	if rms := math.Sqrt(energy / float64(frames)); rms < 800 {
		t.Errorf("the caller hears the reply at %.0f RMS", rms)
	}
	if find(downs, 2).Call {
		t.Error("the call still shows after its hold time")
	}
}

// A talker's uplink lost on the way is filled in, briefly; a pack gone quiet is forgotten.
func TestLossAndForgetting(t *testing.T) {
	e := New(opus.Config{})
	defer e.Close()
	a, b := newTalker(t, 1, 440), newTalker(t, 2, 660)
	for n := uint32(0); n < 10; n++ {
		run(t, e, n, a.up(0x1, true), b.up(0, false))
	}
	for n := uint32(10); n < 10+MaxConcealed+2; n++ {
		d := find(run(t, e, n, b.up(0, false)), 2)
		if filled := n < 10+MaxConcealed; filled != (d.Audio != nil) {
			t.Fatalf("frame %d: audio %v", n, d.Audio != nil)
		}
	}
	st := e.Stats()
	if len(st) != 2 || st[0].Missing != MaxConcealed+2 || st[0].Concealed != MaxConcealed || st[1].Missing != 0 {
		t.Fatalf("stats %+v", st)
	}
	for n := uint32(15); n < 15+ForgetFrames; n++ {
		run(t, e, n, b.up(0, false))
	}
	if st := e.Stats(); len(st) != 1 || st[0].Pack != (PackKey{1, 2}) {
		t.Fatalf("after 5 s: %+v", st)
	}
}

// Two bases in the same frame: packs on both hear each other; each base gets its own packs.
func TestTwoCells(t *testing.T) {
	e := New(opus.Config{})
	defer e.Close()
	a, b := newTalker(t, 1, 440), newTalker(t, 1, 660) // pack ID 1 on both cells
	var out map[uint8][]wire.Down
	var heard float64
	for n := uint32(0); n < 15; n++ {
		var err error
		out, err = e.Frame(n, map[uint8][]wire.Up{1: {a.up(0x1, true)}, 2: {b.up(0, false)}})
		if err != nil {
			t.Fatal(err)
		}
		if len(out[2]) == 1 {
			heard = b.level(t, out[2][0])
		}
	}
	if len(out[1]) != 1 || len(out[2]) != 1 || heard < 800 || out[1][0].Audio != nil {
		t.Fatalf("cell 1 %+v, cell 2 %+v", out[1], out[2])
	}
}

func BenchmarkTwelvePacks(b *testing.B) {
	e := New(opus.Config{})
	defer e.Close()
	t := &testing.T{}
	var talkers []*talker
	ups := make([]wire.Up, 12)
	for i := 0; i < 12; i++ {
		enc, _ := opus.NewEncoder(packCfg)
		dec, _ := opus.NewDecoder()
		talkers = append(talkers, &talker{id: uint8(i + 1), hz: 300 + 50*float64(i), enc: enc, dec: dec})
	}
	_ = t
	for i, k := range talkers {
		ups[i] = k.up(1<<(i%4), i < 4) // four talking at once
	}
	b.ResetTimer()
	for n := 0; n < b.N; n++ {
		if _, err := e.Frame(uint32(n), map[uint8][]wire.Up{1: ups}); err != nil {
			b.Fatal(err)
		}
	}
	_ = mix.FrameSamples
}
