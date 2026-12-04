// Package opus is the server's speech codec: libopus through cgo, set up the same way as the
// firmware's wrapper (components/otc_audio/src/codec.c): 16 kHz mono, 20 ms frames, every
// frame capped at the radio slot.
//
// It needs the system's libopus (1.6 or later) and pkg-config: `brew install opus
// pkg-config` on a Mac, `apt install libopus-dev pkg-config` on Debian or Ubuntu.
//
// The server can afford more than a pack: DefaultConfig is complexity 5 with audio to 8 kHz
// and loss recovery, where the packs use complexity 1 and 6 kHz (docs/ARCHITECTURE.md,
// "Codec settings"). Opus streams decode the same whichever settings made them.
package opus

/*
#cgo pkg-config: opus
#include <opus.h>

// The ctl calls are variadic macros, which cgo cannot call directly.
static int enc_set(OpusEncoder *e, int bitrate, int vbr, int complexity, int band, int fec, int loss) {
	int err = opus_encoder_ctl(e, OPUS_SET_BITRATE(bitrate));
	err |= opus_encoder_ctl(e, OPUS_SET_VBR(vbr));
	err |= opus_encoder_ctl(e, OPUS_SET_VBR_CONSTRAINT(1));
	err |= opus_encoder_ctl(e, OPUS_SET_COMPLEXITY(complexity));
	err |= opus_encoder_ctl(e, OPUS_SET_MAX_BANDWIDTH(band));
	err |= opus_encoder_ctl(e, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
	err |= opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(fec));
	err |= opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(loss));
	err |= opus_encoder_ctl(e, OPUS_SET_DTX(0));
	return err;
}
*/
import "C"

import (
	"errors"
	"fmt"
	"unsafe"
)

const (
	SampleRate   = 16000
	FrameSamples = 320 // 20 ms
	MaxBytes     = 60  // the radio slot: protocol.AudioMaxBytes (the AES tag took 4 of the old 64)
)

// Config is how an encoder is set up. It matches otc_codec_config_t.
type Config struct {
	Bitrate         int  // bits per second, 6000..24000 (MaxBytes a frame)
	Complexity      int  // 0..10
	FEC             bool // a low-rate copy of the previous frame in each packet
	ExpectedLossPct int  // 0..100: how much to spend on that copy
	VBR             bool // frames vary in size around Bitrate (never over MaxFrameBytes)
	MaxFrameBytes   int  // the slot: no frame is ever bigger; 0 means Bitrate / 400
	AudioHz         int  // highest audio frequency: 4000, 6000 or 8000 (0 means 8000)
}

// DefaultConfig is what the server encodes listeners' mixes with.
var DefaultConfig = Config{Bitrate: 24000, Complexity: 5, FEC: true, ExpectedLossPct: 10, VBR: true,
	MaxFrameBytes: MaxBytes, AudioHz: 8000}

// ErrConfig is returned for settings out of range.
var ErrConfig = errors.New("opus: setting out of range")

type opusError int

func (e opusError) Error() string { return "opus: " + C.GoString(C.opus_strerror(C.int(e))) }

func (c Config) band() (C.int, error) {
	switch c.AudioHz {
	case 0, 8000:
		return C.OPUS_BANDWIDTH_WIDEBAND, nil
	case 6000:
		return C.OPUS_BANDWIDTH_MEDIUMBAND, nil
	case 4000:
		return C.OPUS_BANDWIDTH_NARROWBAND, nil
	}
	return 0, ErrConfig
}

func (c Config) slot() int {
	if c.MaxFrameBytes != 0 {
		return c.MaxFrameBytes
	}
	return c.Bitrate / (8 * 50)
}

func (c Config) check() error {
	if c.Bitrate < 6000 || c.Bitrate > MaxBytes*8*50 || c.Complexity < 0 || c.Complexity > 10 ||
		c.ExpectedLossPct < 0 || c.ExpectedLossPct > 100 || c.MaxFrameBytes < 0 || c.MaxFrameBytes > MaxBytes ||
		c.slot()*8*50 < c.Bitrate {
		return ErrConfig
	}
	_, err := c.band()
	return err
}

func b2i(b bool) C.int {
	if b {
		return 1
	}
	return 0
}

// Encoder encodes one stream. Not safe for use by several goroutines at once.
type Encoder struct {
	st   *C.OpusEncoder
	slot int
}

// NewEncoder makes an encoder. Its memory is outside Go's heap: call Close when done.
func NewEncoder(cfg Config) (*Encoder, error) {
	if err := cfg.check(); err != nil {
		return nil, err
	}
	var e C.int
	st := C.opus_encoder_create(SampleRate, 1, C.OPUS_APPLICATION_VOIP, &e)
	if e != C.OPUS_OK {
		return nil, opusError(e)
	}
	enc := &Encoder{st: st}
	if err := enc.Configure(cfg); err != nil {
		enc.Close()
		return nil, err
	}
	return enc, nil
}

// Configure changes the settings of a running encoder.
func (e *Encoder) Configure(cfg Config) error {
	if err := cfg.check(); err != nil {
		return err
	}
	band, _ := cfg.band()
	if r := C.enc_set(e.st, C.int(cfg.Bitrate), b2i(cfg.VBR), C.int(cfg.Complexity), band, b2i(cfg.FEC),
		C.int(cfg.ExpectedLossPct)); r != C.OPUS_OK {
		return fmt.Errorf("opus: configure: %w", opusError(r))
	}
	e.slot = cfg.slot()
	return nil
}

// Encode one frame of FrameSamples samples into out (at least the slot size), returning the
// number of bytes written.
func (e *Encoder) Encode(pcm []int16, out []byte) (int, error) {
	if len(pcm) < FrameSamples || len(out) < e.slot {
		return 0, ErrConfig
	}
	n := C.opus_encode(e.st, (*C.opus_int16)(unsafe.Pointer(&pcm[0])), FrameSamples,
		(*C.uchar)(unsafe.Pointer(&out[0])), C.opus_int32(e.slot))
	if n < 0 {
		return 0, opusError(n)
	}
	return int(n), nil
}

// Close frees the encoder.
func (e *Encoder) Close() {
	if e.st != nil {
		C.opus_encoder_destroy(e.st)
		e.st = nil
	}
}

// Decoder decodes one stream. Not safe for use by several goroutines at once.
type Decoder struct {
	st *C.OpusDecoder
}

// NewDecoder makes a decoder. Call Close when done.
func NewDecoder() (*Decoder, error) {
	var e C.int
	st := C.opus_decoder_create(SampleRate, 1, &e)
	if e != C.OPUS_OK {
		return nil, opusError(e)
	}
	return &Decoder{st: st}, nil
}

func (d *Decoder) decode(pkt []byte, pcm []int16, fec C.int) error {
	if len(pcm) < FrameSamples {
		return ErrConfig
	}
	var p *C.uchar
	if len(pkt) > 0 {
		p = (*C.uchar)(unsafe.Pointer(&pkt[0]))
	}
	n := C.opus_decode(d.st, p, C.opus_int32(len(pkt)), (*C.opus_int16)(unsafe.Pointer(&pcm[0])), FrameSamples, fec)
	if n < 0 {
		return opusError(n)
	}
	if n != FrameSamples {
		return fmt.Errorf("opus: decoded %d samples, expected %d", n, FrameSamples)
	}
	return nil
}

// Decode one received frame into pcm (at least FrameSamples long).
func (d *Decoder) Decode(pkt []byte, pcm []int16) error {
	if len(pkt) == 0 {
		return ErrConfig
	}
	return d.decode(pkt, pcm, 0)
}

// DecodeLost makes up a plausible continuation for a frame that never arrived.
func (d *Decoder) DecodeLost(pcm []int16) error { return d.decode(nil, pcm, 0) }

// DecodeRecover rebuilds a lost frame from the copy the next packet carries (or conceals it
// if there is none). The next packet must still be passed to Decode afterwards.
func (d *Decoder) DecodeRecover(next []byte, pcm []int16) error {
	if len(next) == 0 {
		return d.DecodeLost(pcm)
	}
	return d.decode(next, pcm, 1)
}

// Close frees the decoder.
func (d *Decoder) Close() {
	if d.st != nil {
		C.opus_decoder_destroy(d.st)
		d.st = nil
	}
}

// Version is the libopus version string, for the start-up log.
func Version() string { return C.GoString(C.opus_get_version_string()) }
