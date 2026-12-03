// Package protocol is the Go copy of the OpenTheatreComms air protocol. The C code in
// Firmware/common is the reference; both are tested against the same vectors
// (Firmware/common/testdata/vectors.txt), so a change on one side that the other does not
// follow fails a test. See Firmware/docs/PROTOCOL.md for the formats.
package protocol

import (
	"encoding/binary"
	"errors"
)

const (
	Version = 0 // 0 means "still changing": packs refuse to join another version

	FrameUS         = 20000
	SampleRateHz    = 16000
	SamplesPerFrame = 320

	MaxSlots  = 12
	NumKeys   = 4
	PackIDMax = 254 // pack IDs are 1..254; 0 means none
	UIDBytes  = 6
	KeyBytes  = 16

	HdrBytes         = 8
	PktMaxBytes      = 72 // on air: header, control block, audio and the tag together
	TagBytes         = 4  // authentication tag (crypto.go)
	PlainMaxBytes    = PktMaxBytes - TagBytes
	AudioMaxBytes    = PlainMaxBytes - HdrBytes
	CtrlMaxBytes     = 24
	CtrlPayloadMax   = CtrlMaxBytes - 2
	BeaconFixedBytes = 15
	BeaconMaxBytes   = BeaconFixedBytes + MaxSlots + CtrlMaxBytes
	JoinReqBytes     = 18
	JoinAckBytes     = 12
)

// Packet types: the high four bits of the first byte.
const (
	PktInvalid   = 0
	PktBeacon    = 1
	PktJoinReq   = 2
	PktPairHello = 3 // join slot: a pack in pairing mode asks a base in pairing mode
	PktUplink    = 4
	PktDownlink  = 5
	PktPairUp    = 6 // a slot given for pairing: the pack's public key
	PktPairDown  = 7 // and the base's answer, once ready
)

// Control message types.
const (
	CtrlJoinAck    = 0x01
	CtrlJoinNak    = 0x02
	CtrlPairOpen   = 0x03 // beacon: this base is in pairing mode; payload its name
	CtrlPairSlot   = 0x04 // beacon: a slot for a pack's pairing
	CtrlKeyProfile = 0x10
	CtrlLevels     = 0x11
	CtrlName       = 0x12
	CtrlConfig     = 0x13
	CtrlTalkOff    = 0x14
	CtrlTalkers    = 0x15

	NameMaxBytes = 12 // a pack's name in a CtrlName message
)

// Flag bits in the low nibble of byte 0.
const (
	flagCtrl        = 0x8
	flagDTX         = 0x4
	flagUpReply     = 0x2
	flagDownCall    = 0x2
	flagBcnJoinOpen = 0x8
	flagBcnServer   = 0x4
	flagBcnNoServer = 0x2
	flagBcnCtrl     = 0x1
)

// ErrInvalid is returned for a packet that is malformed, or fields that are out of range.
var ErrInvalid = errors.New("protocol: invalid packet or field")

// Ctrl is a control block: on the wire [length][type][payload], length counting type + payload.
type Ctrl struct {
	Type uint8
	Data []byte // 0..CtrlPayloadMax bytes
}

// Type returns the type of a received packet, or PktInvalid.
func Type(b []byte) int {
	if len(b) == 0 {
		return PktInvalid
	}
	switch t := int(b[0] >> 4); t {
	case PktBeacon, PktJoinReq, PktPairHello, PktUplink, PktDownlink, PktPairUp, PktPairDown:
		return t
	}
	return PktInvalid
}

func packIDOK(id uint8) bool { return id >= 1 && id <= PackIDMax }

func ctrlPut(out []byte, c *Ctrl) []byte {
	out = append(out, uint8(1+len(c.Data)), c.Type)
	return append(out, c.Data...)
}

// ctrlGet parses a control block at the start of b, returning it and the bytes used.
func ctrlGet(b []byte) (*Ctrl, int, error) {
	if len(b) < 2 {
		return nil, 0, ErrInvalid
	}
	blen := int(b[0])
	if blen < 1 || blen > CtrlMaxBytes-1 || 1+blen > len(b) {
		return nil, 0, ErrInvalid
	}
	return &Ctrl{Type: b[1], Data: append([]byte(nil), b[2:1+blen]...)}, 1 + blen, nil
}

// audioPkt is the part of the uplink and downlink that is laid out the same way.
type audioPkt struct {
	packID                       uint8
	seq                          uint16
	b4, b5                       uint8
	loss, rssi, ctrlSeq, ctrlAck uint8
	ctrl                         *Ctrl
	audio                        []byte
}

func (p *audioPkt) encode(typ, flags uint8) ([]byte, error) {
	if !packIDOK(p.packID) || p.loss > 15 || p.rssi > 15 || p.ctrlSeq > 15 || p.ctrlAck > 15 ||
		len(p.audio) > AudioMaxBytes || (p.ctrl != nil && len(p.ctrl.Data) > CtrlPayloadMax) {
		return nil, ErrInvalid
	}
	total := HdrBytes + len(p.audio)
	if p.ctrl != nil {
		total += 2 + len(p.ctrl.Data)
	}
	if total > PlainMaxBytes {
		return nil, ErrInvalid // a control block that does not fit beside the audio replaces it
	}
	if p.ctrl != nil {
		flags |= flagCtrl
	}
	if len(p.audio) == 0 {
		flags |= flagDTX
	}
	out := make([]byte, HdrBytes, PlainMaxBytes)
	out[0] = typ<<4 | flags
	out[1] = p.packID
	binary.LittleEndian.PutUint16(out[2:], p.seq)
	out[4] = p.b4
	out[5] = p.b5
	out[6] = p.rssi | p.loss<<4
	out[7] = p.ctrlAck | p.ctrlSeq<<4
	if p.ctrl != nil {
		out = ctrlPut(out, p.ctrl)
	}
	return append(out, p.audio...), nil
}

func decodeAudioPkt(b []byte, typ uint8) (*audioPkt, uint8, error) {
	if len(b) < HdrBytes || len(b) > PlainMaxBytes || b[0]>>4 != typ || !packIDOK(b[1]) {
		return nil, 0, ErrInvalid
	}
	flags := b[0] & 0x0f
	p := &audioPkt{
		packID:  b[1],
		seq:     binary.LittleEndian.Uint16(b[2:]),
		b4:      b[4],
		b5:      b[5],
		rssi:    b[6] & 0x0f,
		loss:    b[6] >> 4,
		ctrlAck: b[7] & 0x0f,
		ctrlSeq: b[7] >> 4,
	}
	n := HdrBytes
	if flags&flagCtrl != 0 {
		c, used, err := ctrlGet(b[n:])
		if err != nil {
			return nil, 0, err
		}
		p.ctrl = c
		n += used
	}
	audio := b[n:]
	// The flag and the length must agree: a mismatch means a corrupt or foreign packet.
	if len(audio) > AudioMaxBytes || (flags&flagDTX != 0) != (len(audio) == 0) {
		return nil, 0, ErrInvalid
	}
	if len(audio) > 0 {
		p.audio = append([]byte(nil), audio...)
	}
	return p, flags, nil
}

// Uplink is a pack's packet to the base, sent every frame whether or not it is talking.
type Uplink struct {
	PackID   uint8
	Seq      uint16 // low 16 bits of the frame counter the audio belongs to
	KeyMask  uint8  // bit n: talk key n+1 is open
	CallMask uint8  // bit n: calling on key n+1
	Reply    bool   // talking to the last caller
	Battery  uint8  // percent, 0..100
	Charging bool
	Loss     uint8 // downlinks missed in the last 16 frames, 0..15
	RSSIStep uint8 // see RSSIToStep
	CtrlSeq  uint8
	CtrlAck  uint8
	Ctrl     *Ctrl  // nil if none
	Audio    []byte // one Opus frame; empty if not talking
}

// Encode returns the packet's bytes.
func (u *Uplink) Encode() ([]byte, error) {
	if u.KeyMask > 0x0f || u.CallMask > 0x0f || u.Battery > 100 {
		return nil, ErrInvalid
	}
	p := audioPkt{packID: u.PackID, seq: u.Seq, b4: u.KeyMask | u.CallMask<<4, b5: u.Battery,
		loss: u.Loss, rssi: u.RSSIStep, ctrlSeq: u.CtrlSeq, ctrlAck: u.CtrlAck, ctrl: u.Ctrl, audio: u.Audio}
	if u.Charging {
		p.b5 |= 0x80
	}
	var flags uint8
	if u.Reply {
		flags = flagUpReply
	}
	return p.encode(PktUplink, flags)
}

// DecodeUplink parses an uplink packet.
func DecodeUplink(b []byte) (*Uplink, error) {
	p, flags, err := decodeAudioPkt(b, PktUplink)
	if err != nil {
		return nil, err
	}
	battery := p.b5 & 0x7f
	if battery > 100 {
		battery = 100 // a faulty pack's reading is clamped, not dropped
	}
	return &Uplink{PackID: p.packID, Seq: p.seq, KeyMask: p.b4 & 0x0f, CallMask: p.b4 >> 4,
		Reply: flags&flagUpReply != 0, Battery: battery, Charging: p.b5&0x80 != 0, Loss: p.loss,
		RSSIStep: p.rssi, CtrlSeq: p.ctrlSeq, CtrlAck: p.ctrlAck, Ctrl: p.ctrl, Audio: p.audio}, nil
}

// Downlink is the base's packet to one pack, carrying that pack's personal mix.
type Downlink struct {
	PackID   uint8
	Seq      uint16
	Call     bool  // someone is calling this pack
	CallerID uint8 // who, or 0
	CallKeys uint8 // bit n: flash key n+1
	Activity uint8 // bit n: someone is talking on the channel behind key n+1
	Loss     uint8 // the base's view of this pack's uplink
	RSSIStep uint8
	CtrlSeq  uint8
	CtrlAck  uint8
	Ctrl     *Ctrl
	Audio    []byte // empty: silence
}

// Encode returns the packet's bytes.
func (d *Downlink) Encode() ([]byte, error) {
	if d.CallKeys > 0x0f || d.Activity > 0x0f || d.CallerID > PackIDMax {
		return nil, ErrInvalid
	}
	p := audioPkt{packID: d.PackID, seq: d.Seq, b4: d.CallerID, b5: d.Activity | d.CallKeys<<4,
		loss: d.Loss, rssi: d.RSSIStep, ctrlSeq: d.CtrlSeq, ctrlAck: d.CtrlAck, ctrl: d.Ctrl, audio: d.Audio}
	var flags uint8
	if d.Call {
		flags = flagDownCall
	}
	return p.encode(PktDownlink, flags)
}

// DecodeDownlink parses a downlink packet.
func DecodeDownlink(b []byte) (*Downlink, error) {
	p, flags, err := decodeAudioPkt(b, PktDownlink)
	if err != nil {
		return nil, err
	}
	if p.b4 > PackIDMax {
		return nil, ErrInvalid
	}
	return &Downlink{PackID: p.packID, Seq: p.seq, Call: flags&flagDownCall != 0, CallerID: p.b4,
		CallKeys: p.b5 >> 4, Activity: p.b5 & 0x0f, Loss: p.loss, RSSIStep: p.rssi,
		CtrlSeq: p.ctrlSeq, CtrlAck: p.ctrlAck, Ctrl: p.ctrl, Audio: p.audio}, nil
}

// Beacon is the base's packet to everyone at the start of every frame.
type Beacon struct {
	JoinOpen bool
	Server   bool // a mixer server is mixing (false: the base mixes by itself)
	NoServer bool // networked mode, but the server has gone quiet
	Version  uint8
	NetID    uint16
	CellID   uint8
	Frame    uint32
	Layout   Layout
	SlotPack []uint8 // pack ID in each slot (0 = free); length Layout.NSlots
	Ctrl     *Ctrl
}

// Encode returns the packet's bytes.
func (b *Beacon) Encode() ([]byte, error) {
	if !b.Layout.Valid() || (b.Server && b.NoServer) || len(b.SlotPack) != int(b.Layout.NSlots) ||
		(b.Ctrl != nil && len(b.Ctrl.Data) > CtrlPayloadMax) {
		return nil, ErrInvalid
	}
	for _, id := range b.SlotPack {
		if id > PackIDMax {
			return nil, ErrInvalid
		}
	}
	var flags uint8
	if b.JoinOpen {
		flags |= flagBcnJoinOpen
	}
	if b.Server {
		flags |= flagBcnServer
	}
	if b.NoServer {
		flags |= flagBcnNoServer
	}
	if b.Ctrl != nil {
		flags |= flagBcnCtrl
	}
	out := make([]byte, BeaconFixedBytes, BeaconMaxBytes)
	out[0] = PktBeacon<<4 | flags
	out[1] = b.Version
	binary.LittleEndian.PutUint16(out[2:], b.NetID)
	out[4] = b.CellID
	binary.LittleEndian.PutUint32(out[5:], b.Frame)
	out[9] = b.Layout.NSlots
	out[10] = uint8(b.Layout.BeaconUS / LayoutUnitUS)
	out[11] = uint8(b.Layout.JoinUS / LayoutUnitUS)
	out[12] = uint8(b.Layout.UpUS / LayoutUnitUS)
	out[13] = uint8(b.Layout.GapUS / LayoutUnitUS)
	out[14] = uint8(b.Layout.DownUS / LayoutUnitUS)
	out = append(out, b.SlotPack...)
	if b.Ctrl != nil {
		out = ctrlPut(out, b.Ctrl)
	}
	return out, nil
}

// DecodeBeacon parses a beacon.
func DecodeBeacon(in []byte) (*Beacon, error) {
	if len(in) < BeaconFixedBytes || len(in) > BeaconMaxBytes || in[0]>>4 != PktBeacon {
		return nil, ErrInvalid
	}
	flags := in[0] & 0x0f
	b := &Beacon{
		JoinOpen: flags&flagBcnJoinOpen != 0,
		Server:   flags&flagBcnServer != 0,
		NoServer: flags&flagBcnNoServer != 0,
		Version:  in[1],
		NetID:    binary.LittleEndian.Uint16(in[2:]),
		CellID:   in[4],
		Frame:    binary.LittleEndian.Uint32(in[5:]),
		Layout: Layout{
			NSlots:   in[9],
			BeaconUS: uint16(in[10]) * LayoutUnitUS,
			JoinUS:   uint16(in[11]) * LayoutUnitUS,
			UpUS:     uint16(in[12]) * LayoutUnitUS,
			GapUS:    uint16(in[13]) * LayoutUnitUS,
			DownUS:   uint16(in[14]) * LayoutUnitUS,
		},
	}
	if (b.Server && b.NoServer) || !b.Layout.Valid() {
		return nil, ErrInvalid
	}
	n := BeaconFixedBytes + int(b.Layout.NSlots)
	if len(in) < n {
		return nil, ErrInvalid
	}
	b.SlotPack = append([]uint8(nil), in[BeaconFixedBytes:n]...)
	for _, id := range b.SlotPack {
		if id > PackIDMax {
			return nil, ErrInvalid
		}
	}
	if flags&flagBcnCtrl != 0 {
		c, used, err := ctrlGet(in[n:])
		if err != nil {
			return nil, err
		}
		b.Ctrl = c
		n += used
	}
	if n != len(in) {
		return nil, ErrInvalid
	}
	return b, nil
}

// JoinReq is a pack's request for a slot, sent in the join slot.
type JoinReq struct {
	Version uint8
	NetID   uint16
	UID     [UIDBytes]byte
	Nonce   uint32
}

const (
	joinReqSigned = 14
	joinAckSigned = 8
	joinAckDomain = 0xA1
)

func joinReqTag(pkt []byte, key *[KeyBytes]byte, frame uint32) uint32 {
	m := make([]byte, joinReqSigned+4)
	copy(m, pkt[:joinReqSigned])
	binary.LittleEndian.PutUint32(m[joinReqSigned:], frame)
	return MAC32(key, m)
}

// Encode returns the request's bytes, tagged with the network key and the frame it is sent in.
func (r *JoinReq) Encode(key *[KeyBytes]byte, frame uint32) []byte {
	out := make([]byte, JoinReqBytes)
	out[0] = PktJoinReq << 4
	out[1] = r.Version
	binary.LittleEndian.PutUint16(out[2:], r.NetID)
	copy(out[4:], r.UID[:])
	binary.LittleEndian.PutUint32(out[10:], r.Nonce)
	binary.LittleEndian.PutUint32(out[14:], joinReqTag(out, key, frame))
	return out
}

// DecodeJoinReq parses a join request without checking its tag.
func DecodeJoinReq(b []byte) (*JoinReq, error) {
	if len(b) != JoinReqBytes || b[0]>>4 != PktJoinReq {
		return nil, ErrInvalid
	}
	r := &JoinReq{Version: b[1], NetID: binary.LittleEndian.Uint16(b[2:]), Nonce: binary.LittleEndian.Uint32(b[10:])}
	copy(r.UID[:], b[4:10])
	return r, nil
}

// VerifyJoinReq reports whether a join request was made with this key for this frame.
func VerifyJoinReq(b []byte, key *[KeyBytes]byte, frame uint32) bool {
	if len(b) != JoinReqBytes || b[0]>>4 != PktJoinReq {
		return false
	}
	return binary.LittleEndian.Uint32(b[14:]) == joinReqTag(b, key, frame)
}

// JoinAck is the base's answer: the payload of a CtrlJoinAck control block in a beacon.
type JoinAck struct {
	UID    [UIDBytes]byte
	PackID uint8
	Slot   uint8
}

func joinAckTag(payload []byte, key *[KeyBytes]byte, nonce uint32) uint32 {
	m := make([]byte, 1+joinAckSigned+4)
	m[0] = joinAckDomain
	copy(m[1:], payload[:joinAckSigned])
	binary.LittleEndian.PutUint32(m[1+joinAckSigned:], nonce)
	return MAC32(key, m)
}

// Encode returns the answer's bytes, tagged with the key and the request's nonce.
func (a *JoinAck) Encode(key *[KeyBytes]byte, nonce uint32) ([]byte, error) {
	if !packIDOK(a.PackID) || a.Slot >= MaxSlots {
		return nil, ErrInvalid
	}
	out := make([]byte, JoinAckBytes)
	copy(out, a.UID[:])
	out[6] = a.PackID
	out[7] = a.Slot
	binary.LittleEndian.PutUint32(out[8:], joinAckTag(out, key, nonce))
	return out, nil
}

// DecodeJoinAck parses a join answer without checking its tag.
func DecodeJoinAck(b []byte) (*JoinAck, error) {
	if len(b) != JoinAckBytes || !packIDOK(b[6]) || b[7] >= MaxSlots {
		return nil, ErrInvalid
	}
	a := &JoinAck{PackID: b[6], Slot: b[7]}
	copy(a.UID[:], b[:6])
	return a, nil
}

// VerifyJoinAck reports whether a join answer was made with this key for this nonce.
func VerifyJoinAck(b []byte, key *[KeyBytes]byte, nonce uint32) bool {
	if len(b) != JoinAckBytes {
		return false
	}
	return binary.LittleEndian.Uint32(b[8:]) == joinAckTag(b, key, nonce)
}

// RSSIToStep converts dBm to the 5 dB steps packets carry: 0 is -110 dBm or weaker, 15 is
// -35 dBm or stronger.
func RSSIToStep(dbm int) uint8 {
	switch {
	case dbm <= -110:
		return 0
	case dbm >= -35:
		return 15
	}
	return uint8((dbm + 110) / 5)
}

// StepToRSSI is the lower edge, in dBm, of a signal strength step.
func StepToRSSI(step uint8) int {
	if step > 15 {
		step = 15
	}
	return -110 + 5*int(step)
}
