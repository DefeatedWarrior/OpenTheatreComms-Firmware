package opus

import (
	"math"
	"testing"
)

// Voice-like test audio, as in components/otc_audio/test/test_codec.c: a buzz whose pitch
// glides and whose loudness comes in syllables.
func speech(frames int) []int16 {
	out := make([]int16, frames*FrameSamples)
	phase := 0.0
	for i := range out {
		t := float64(i) / SampleRate
		pitch := 140 + 60*math.Sin(2*math.Pi*1.3*t) + 25*math.Sin(2*math.Pi*5.1*t)
		phase += 2 * math.Pi * pitch / SampleRate
		syllable := 0.55 + 0.45*math.Sin(2*math.Pi*3.7*t)
		v := 0.0
		for h := 1; h <= 12; h++ {
			w := 1.0
			if h == 3 || h == 4 || h == 9 {
				w = 2
			}
			v += math.Sin(float64(h)*phase) / float64(h) * w
		}
		out[i] = int16(5000 * syllable * v)
	}
	return out
}

func energy(a []int16) float64 {
	e := 0.0
	for _, v := range a {
		e += float64(v) * float64(v)
	}
	return e
}

func diffEnergy(a, b []int16) float64 {
	e := 0.0
	for i := range a {
		d := float64(a[i]) - float64(b[i])
		e += d * d
	}
	return e
}

func TestConfigChecks(t *testing.T) {
	bad := []Config{
		{Bitrate: 5000},
		{Bitrate: 26000},
		{Bitrate: 24000, Complexity: 11},
		{Bitrate: 24000, AudioHz: 5000},
		{Bitrate: 24000, MaxFrameBytes: 65},
		{Bitrate: 24000, MaxFrameBytes: 50, VBR: true}, // the average does not fit the slot
		{Bitrate: 24000, ExpectedLossPct: 101},
	}
	for _, c := range bad {
		if e, err := NewEncoder(c); err == nil {
			e.Close()
			t.Errorf("%+v accepted", c)
		}
	}
	e, err := NewEncoder(DefaultConfig)
	if err != nil {
		t.Fatal(err)
	}
	defer e.Close()
	if err := e.Configure(Config{Bitrate: 1}); err == nil {
		t.Error("Configure accepted a bad setting")
	}
	if _, err := e.Encode(make([]int16, 10), make([]byte, MaxBytes)); err == nil {
		t.Error("short frame accepted")
	}
	t.Logf("%s", Version())
}

// The server's settings: every frame within the slot, wideband kept, and a lost frame
// rebuilt from the next packet far better than concealment can guess it.
func TestRoundTripAndRecovery(t *testing.T) {
	const frames = 150
	in := speech(frames)
	enc, err := NewEncoder(DefaultConfig)
	if err != nil {
		t.Fatal(err)
	}
	defer enc.Close()
	pkts := make([][]byte, frames)
	total := 0
	for f := range pkts {
		buf := make([]byte, MaxBytes)
		n, err := enc.Encode(in[f*FrameSamples:], buf)
		if err != nil || n == 0 || n > MaxBytes {
			t.Fatalf("frame %d: %d bytes, %v", f, n, err)
		}
		// The first byte says the band: 8..11 is SILK wideband, 12..15 hybrid (not at 16 kHz).
		if f >= 25 && buf[0]>>3 < 8 {
			t.Errorf("frame %d narrower than wideband (config %d)", f, buf[0]>>3)
		}
		pkts[f] = buf[:n]
		total += n
	}
	t.Logf("average %.1f bytes a frame", float64(total)/frames)

	var dec [3]*Decoder
	for i := range dec {
		if dec[i], err = NewDecoder(); err != nil {
			t.Fatal(err)
		}
		defer dec[i].Close()
	}
	ref, rec, con := make([]int16, FrameSamples), make([]int16, FrameSamples), make([]int16, FrameSamples)
	var errRec, errCon, lostEnergy float64
	lost := 0
	for f := 0; f+1 < frames; f++ {
		if err := dec[0].Decode(pkts[f], ref); err != nil {
			t.Fatal(err)
		}
		if f >= 30 && f%10 == 5 {
			if dec[1].DecodeRecover(pkts[f+1], rec) != nil || dec[2].DecodeLost(con) != nil {
				t.Fatal("recover or conceal failed")
			}
			errRec += diffEnergy(rec, ref)
			errCon += diffEnergy(con, ref)
			lostEnergy += energy(ref)
			lost++
		} else if dec[1].Decode(pkts[f], rec) != nil || dec[2].Decode(pkts[f], con) != nil {
			t.Fatal("decode failed")
		}
	}
	t.Logf("%d lost frames: error after recovery %.0f %%, after concealment %.0f %%", lost,
		100*errRec/lostEnergy, 100*errCon/lostEnergy)
	if errRec >= 0.7*errCon {
		t.Error("recovery is not clearly better than concealment: is the copy being sent?")
	}
	if err := dec[0].Decode(nil, ref); err == nil {
		t.Error("empty packet accepted")
	}
}

// Per-frame calls must not allocate: the server makes one encode per listener per frame.
func TestNoAllocation(t *testing.T) {
	enc, _ := NewEncoder(DefaultConfig)
	defer enc.Close()
	dec, _ := NewDecoder()
	defer dec.Close()
	pcm := speech(1)
	out := make([]byte, MaxBytes)
	n, _ := enc.Encode(pcm, out)
	if a := testing.AllocsPerRun(50, func() {
		enc.Encode(pcm, out)
		dec.Decode(out[:n], pcm)
	}); a != 0 {
		t.Errorf("%v allocations per frame", a)
	}
}

func BenchmarkEncode(b *testing.B) {
	enc, _ := NewEncoder(DefaultConfig)
	defer enc.Close()
	in := speech(50)
	out := make([]byte, MaxBytes)
	f := 0
	for b.Loop() {
		enc.Encode(in[(f%50)*FrameSamples:], out)
		f++
	}
}
