package mix

import (
	"strconv"
	"strings"
	"testing"

	"opentheatrecomms/server/internal/testvec"
)

const vectors = "../../components/otc_audio/testdata/mix_vectors.txt"

func TestLevelVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "level") {
		if got := LevelGain(uint8(l.Int("level"))); got != uint16(l.Int("gain")) {
			t.Errorf("%v: %d", l, got)
		}
	}
}

// The same noise as gen_mix_vectors.c: each source's audio is not stored in the file, only
// the generator's starting state and amplitude.
func noise(pcm []int16, state *uint32, amplitude int32) {
	for i := range pcm {
		*state = *state*1664525 + 1013904223
		pcm[i] = int16(int32(int16(*state>>16)) * amplitude / 32768)
	}
}

func field(t *testing.T, l testvec.Line, s string) uint64 {
	v, err := strconv.ParseUint(s, 10, 64)
	if err != nil {
		t.Fatalf("%v: %q: %v", l, s, err)
	}
	return v
}

func TestMixVectors(t *testing.T) {
	const frames = 4
	limited := 0
	for _, l := range testvec.Load(t, vectors, "mix") {
		lis := Listener{ID: uint8(l.Int("id")), OwnSource: int(l.Int("own")), ListenChannels: uint16(l.Int("listen"))}
		if lis.OwnSource == Nobody {
			lis.OwnSource = -1
		}
		for c, g := range strings.Split(l.Str("gains"), ",") {
			lis.Gain[c] = uint16(field(t, l, g))
		}
		var (
			srcs   []Source
			state  []uint32
			amp    []int32
			silent []bool
		)
		for _, spec := range strings.Split(l.Str("sources"), ",") {
			p := strings.Split(spec, ":") // seed:amplitude:silent:channels:private_to
			if len(p) != 5 {
				t.Fatalf("%v: source %q", l, spec)
			}
			state = append(state, uint32(field(t, l, p[0])))
			amp = append(amp, int32(field(t, l, p[1])))
			silent = append(silent, p[2] == "1")
			srcs = append(srcs, Source{TalkChannels: uint16(field(t, l, p[3])), PrivateTo: uint8(field(t, l, p[4]))})
		}
		pcm := make([][]int16, len(srcs))
		for s := range pcm {
			pcm[s] = make([]int16, FrameSamples)
		}
		sum := uint32(2166136261)
		heard := 0
		var active uint16
		out := make([]int16, FrameSamples)
		for f := 0; f < frames; f++ {
			for s := range srcs {
				noise(pcm[s], &state[s], amp[s]) // the generator runs for silent sources too
				if !silent[s] {
					srcs[s].PCM = pcm[s]
				}
			}
			h, a := lis.Mix(srcs, out)
			if h {
				heard++
			}
			active = a
			for _, v := range out {
				sum = (sum ^ uint32(uint16(v))) * 16777619
			}
		}
		if heard != int(l.Int("heard")) || active != uint16(l.Int("active")) ||
			lis.LimiterGain() != int32(l.Int("limiter")) || uint64(sum) != l.HexUint("checksum") {
			t.Errorf("%v: heard %d active %d limiter %d checksum %08x; C: heard %s active %s limiter %s checksum %s",
				l, heard, active, lis.LimiterGain(), sum, l.Str("heard"), l.Str("active"), l.Str("limiter"),
				l.Str("checksum"))
		}
		if lis.LimiterGain() < Unity {
			limited++
		}
	}
	if limited == 0 {
		t.Error("no vector engaged the limiter: the limiter is untested")
	}
}

// A mix never allocates: it runs once per listener per frame.
func TestMixDoesNotAllocate(t *testing.T) {
	pcm := make([]int16, FrameSamples)
	for i := range pcm {
		pcm[i] = int16(i * 100)
	}
	srcs := []Source{{PCM: pcm, TalkChannels: 1, PrivateTo: Nobody}, {PCM: pcm, TalkChannels: 2, PrivateTo: 3}}
	lis := Listener{ID: 3, OwnSource: -1, ListenChannels: 1}
	lis.Gain[0] = Unity
	out := make([]int16, FrameSamples)
	if n := testing.AllocsPerRun(100, func() { lis.Mix(srcs, out) }); n != 0 {
		t.Errorf("%v allocations per mix", n)
	}
}

func BenchmarkMix12Sources(b *testing.B) {
	pcm := make([]int16, FrameSamples)
	for i := range pcm {
		pcm[i] = int16(i * 50)
	}
	srcs := make([]Source, 12)
	for i := range srcs {
		srcs[i] = Source{PCM: pcm, TalkChannels: 1 << (i % 4), PrivateTo: Nobody}
	}
	lis := Listener{ID: 1, OwnSource: 0, ListenChannels: 0xf}
	for c := range lis.Gain {
		lis.Gain[c] = Unity / 2
	}
	out := make([]int16, FrameSamples)
	for b.Loop() {
		lis.Mix(srcs, out)
	}
}
