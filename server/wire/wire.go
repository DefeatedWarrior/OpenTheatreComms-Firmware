// Package wire is what a base and the mixer server send each other over UDP, one datagram per
// cell per frame (docs/PROTOCOL.md, "Base and server").
//
// The base sends Up: what it heard in a frame's uplink slots. The server mixes and answers
// with Down: what each pack is to get in the next frame's downlink slots. Bases keep the
// frame clock; the server only follows the frame numbers it is sent. Little-endian, like the
// air protocol.
//
// What changes rarely travels as state in every frame, not as messages: a lost datagram then
// costs nothing that the next one does not put right. Up carries each pack's listen levels
// (from its LEVELS messages); Down carries who is talking on each of a pack's keys, which the
// base sends on as a TALKERS message when it changes.
package wire

import (
	"encoding/binary"
	"errors"

	"opentheatrecomms/server/protocol"
)

const (
	Magic      = 0x544F // "OT" little-endian
	Version    = 1
	HdrBytes   = 12
	UpEntry    = 8 // bytes before the audio
	DownEntry  = 10
	MaxAudio   = 60 // protocol.AudioMaxBytes: one Opus frame, as on air
	MaxEntries = 12 // protocol.MaxSlots: one per slot
	MaxBytes   = HdrBytes + MaxEntries*(DownEntry+MaxAudio)

	TypeUp     = 1
	TypeDown   = 2
	TypeRoster = 3 // base to server, once a second and when a pack joins or leaves
	TypeConfig = 4 // server to base, once a second: each pack's keys and name

	NameMax = 12 // protocol: a NAME message's payload

	RosterEntry = 1 + UIDBytes
	UIDBytes    = 6
	ConfigEntry = 1 + protocol.KeyProfileBytes + 1 // bytes before the name
)

var ErrBad = errors.New("wire: not a valid datagram")

// Header starts every datagram.
type Header struct {
	Type   uint8
	NetID  uint16
	CellID uint8
	Frame  uint32 // Up: the frame whose uplinks these are; Down: the frame to send them in
}

// Up is one pack's uplink as the base heard it.
type Up struct {
	PackID   uint8
	Keys     uint8 // talk keys open, bit n = key n+1
	Reply    bool  // Function held: talking to the last caller
	Calls    uint8 // keys calling
	Battery  uint8 // 0..100 %
	Charging bool
	RSSI     int8     // dBm
	Levels   [4]uint8 // listen level of keys 1..4, 0..15, as the pack last sent them
	// LevelsKnown: the pack has sent its levels since it joined (until then Levels means nothing
	// and the server keeps what it had).
	LevelsKnown bool
	Audio       []byte
}

// Down is what the server wants one pack to get.
type Down struct {
	PackID   uint8
	Call     bool     // someone is calling this pack
	CallerID uint8    // pack calling, 0 none
	CallKeys uint8    // keys to flash for it
	Activity uint8    // someone is talking on key n+1's channel
	Talkers  [4]uint8 // pack talking on each key's channel, 0 nobody (a TALKERS message)
	Audio    []byte
}

func putHeader(b []byte, h Header, n int) {
	binary.LittleEndian.PutUint16(b[0:], Magic)
	b[2] = Version
	b[3] = h.Type
	binary.LittleEndian.PutUint16(b[4:], h.NetID)
	b[6] = h.CellID
	b[7] = uint8(n)
	binary.LittleEndian.PutUint32(b[8:], h.Frame)
}

// ParseHeader reads a datagram's header and its entry count.
func ParseHeader(b []byte) (Header, int, error) {
	if len(b) < HdrBytes || binary.LittleEndian.Uint16(b) != Magic || b[2] != Version ||
		b[3] < TypeUp || b[3] > TypeConfig || int(b[7]) > MaxEntries {
		return Header{}, 0, ErrBad
	}
	h := Header{Type: b[3], NetID: binary.LittleEndian.Uint16(b[4:]), CellID: b[6],
		Frame: binary.LittleEndian.Uint32(b[8:])}
	return h, int(b[7]), nil
}

func packOK(id uint8) bool { return id >= 1 && id <= 254 }

// AppendUp encodes an Up datagram onto out.
func AppendUp(out []byte, h Header, ups []Up) ([]byte, error) {
	h.Type = TypeUp
	if len(ups) > MaxEntries {
		return out, ErrBad
	}
	start := len(out)
	out = append(out, make([]byte, HdrBytes)...)
	putHeader(out[start:], h, len(ups))
	for _, u := range ups {
		if !packOK(u.PackID) || u.Keys > 15 || u.Calls > 15 || u.Battery > 100 || len(u.Audio) > MaxAudio ||
			u.Levels[0] > 15 || u.Levels[1] > 15 || u.Levels[2] > 15 || u.Levels[3] > 15 {
			return out[:start], ErrBad
		}
		flags := u.Keys
		if u.Reply {
			flags |= 0x10
		}
		if u.LevelsKnown {
			flags |= 0x20
		}
		bat := u.Battery
		if u.Charging {
			bat |= 0x80
		}
		out = append(out, u.PackID, flags, u.Calls, bat, byte(u.RSSI), u.Levels[0]|u.Levels[1]<<4,
			u.Levels[2]|u.Levels[3]<<4, byte(len(u.Audio)))
		out = append(out, u.Audio...)
	}
	return out, nil
}

// ParseUp decodes an Up datagram. The audio slices point into b.
func ParseUp(b []byte, ups []Up) (Header, []Up, error) {
	h, n, err := ParseHeader(b)
	if err != nil || h.Type != TypeUp {
		return h, ups[:0], ErrBad
	}
	ups = ups[:0]
	p := b[HdrBytes:]
	for i := 0; i < n; i++ {
		if len(p) < UpEntry || !packOK(p[0]) || p[1]&0xC0 != 0 || p[2] > 15 || p[3]&0x7F > 100 ||
			int(p[7]) > MaxAudio || len(p) < UpEntry+int(p[7]) {
			return h, ups[:0], ErrBad
		}
		u := Up{PackID: p[0], Keys: p[1] & 0x0F, Reply: p[1]&0x10 != 0, LevelsKnown: p[1]&0x20 != 0, Calls: p[2],
			Battery:  p[3] & 0x7F,
			Charging: p[3]&0x80 != 0, RSSI: int8(p[4]), Levels: [4]uint8{p[5] & 0x0F, p[5] >> 4, p[6] & 0x0F, p[6] >> 4}}
		if p[7] > 0 {
			u.Audio = p[UpEntry : UpEntry+int(p[7])]
		}
		ups = append(ups, u)
		p = p[UpEntry+int(p[7]):]
	}
	if len(p) != 0 {
		return h, ups[:0], ErrBad
	}
	return h, ups, nil
}

// AppendDown encodes a Down datagram onto out.
func AppendDown(out []byte, h Header, downs []Down) ([]byte, error) {
	h.Type = TypeDown
	if len(downs) > MaxEntries {
		return out, ErrBad
	}
	start := len(out)
	out = append(out, make([]byte, HdrBytes)...)
	putHeader(out[start:], h, len(downs))
	for _, d := range downs {
		if !packOK(d.PackID) || d.CallKeys > 15 || d.Activity > 15 || len(d.Audio) > MaxAudio ||
			(d.CallerID != 0 && !packOK(d.CallerID)) || d.Talkers[0] == 255 || d.Talkers[1] == 255 ||
			d.Talkers[2] == 255 || d.Talkers[3] == 255 {
			return out[:start], ErrBad
		}
		var flags byte
		if d.Call {
			flags |= 0x01
		}
		out = append(out, d.PackID, flags, d.Activity, d.CallerID, d.CallKeys)
		out = append(out, d.Talkers[:]...)
		out = append(out, byte(len(d.Audio)))
		out = append(out, d.Audio...)
	}
	return out, nil
}

// ParseDown decodes a Down datagram. The audio slices point into b.
func ParseDown(b []byte, downs []Down) (Header, []Down, error) {
	h, n, err := ParseHeader(b)
	if err != nil || h.Type != TypeDown {
		return h, downs[:0], ErrBad
	}
	downs = downs[:0]
	p := b[HdrBytes:]
	for i := 0; i < n; i++ {
		if len(p) < DownEntry || !packOK(p[0]) || p[1]&0xFE != 0 || p[2] > 15 || p[4] > 15 ||
			(p[3] != 0 && !packOK(p[3])) || p[5] == 255 || p[6] == 255 || p[7] == 255 || p[8] == 255 ||
			int(p[9]) > MaxAudio || len(p) < DownEntry+int(p[9]) {
			return h, downs[:0], ErrBad
		}
		d := Down{PackID: p[0], Call: p[1]&0x01 != 0, Activity: p[2], CallerID: p[3], CallKeys: p[4],
			Talkers: [4]uint8{p[5], p[6], p[7], p[8]}}
		if p[9] > 0 {
			d.Audio = p[DownEntry : DownEntry+int(p[9])]
		}
		downs = append(downs, d)
		p = p[DownEntry+int(p[9]):]
	}
	if len(p) != 0 {
		return h, downs[:0], ErrBad
	}
	return h, downs, nil
}

// Member is one pack holding a slot: its pack ID in this cell and its permanent ID (MAC), so
// the server can keep a pack's name and key profile however its pack ID changes.
type Member struct {
	PackID uint8
	UID    [UIDBytes]byte
}

// AppendRoster encodes a Roster datagram: every pack the cell has now.
func AppendRoster(out []byte, h Header, members []Member) ([]byte, error) {
	h.Type = TypeRoster
	if len(members) > MaxEntries {
		return out, ErrBad
	}
	start := len(out)
	out = append(out, make([]byte, HdrBytes)...)
	putHeader(out[start:], h, len(members))
	for _, m := range members {
		if !packOK(m.PackID) {
			return out[:start], ErrBad
		}
		out = append(out, m.PackID)
		out = append(out, m.UID[:]...)
	}
	return out, nil
}

// ParseRoster decodes a Roster datagram.
func ParseRoster(b []byte, members []Member) (Header, []Member, error) {
	h, n, err := ParseHeader(b)
	if err != nil || h.Type != TypeRoster || len(b) != HdrBytes+n*RosterEntry {
		return h, members[:0], ErrBad
	}
	members = members[:0]
	for i := 0; i < n; i++ {
		p := b[HdrBytes+i*RosterEntry:]
		if !packOK(p[0]) {
			return h, members[:0], ErrBad
		}
		m := Member{PackID: p[0]}
		copy(m.UID[:], p[1:RosterEntry])
		members = append(members, m)
	}
	return h, members, nil
}

// Setting is what the server wants a pack to have: its keys, which the base sends on as a
// KEY_PROFILE message, and its name, as a NAME message ("" clears it), each whenever it
// differs from what the pack was last given.
type Setting struct {
	PackID uint8
	Keys   [protocol.NumKeys]protocol.KeyProfile
	Name   string // printable ASCII, at most NameMax bytes
}

func nameOK(n string) bool {
	if len(n) > NameMax {
		return false
	}
	for i := 0; i < len(n); i++ {
		if n[i] < 0x20 || n[i] > 0x7e {
			return false
		}
	}
	return true
}

// AppendConfig encodes a Config datagram.
func AppendConfig(out []byte, h Header, settings []Setting) ([]byte, error) {
	h.Type = TypeConfig
	if len(settings) > MaxEntries {
		return out, ErrBad
	}
	start := len(out)
	out = append(out, make([]byte, HdrBytes)...)
	putHeader(out[start:], h, len(settings))
	for _, st := range settings {
		if !packOK(st.PackID) || !nameOK(st.Name) {
			return out[:start], ErrBad
		}
		var err error
		out = append(out, st.PackID)
		if out, err = protocol.AppendKeyProfile(out, &st.Keys); err != nil {
			return out[:start], ErrBad
		}
		out = append(out, byte(len(st.Name)))
		out = append(out, st.Name...)
	}
	return out, nil
}

// ParseConfig decodes a Config datagram.
func ParseConfig(b []byte, settings []Setting) (Header, []Setting, error) {
	h, n, err := ParseHeader(b)
	if err != nil || h.Type != TypeConfig {
		return h, settings[:0], ErrBad
	}
	settings = settings[:0]
	p := b[HdrBytes:]
	for i := 0; i < n; i++ {
		if len(p) < ConfigEntry || !packOK(p[0]) {
			return h, settings[:0], ErrBad
		}
		keys, err := protocol.DecodeKeyProfile(p[1 : 1+protocol.KeyProfileBytes])
		name := int(p[ConfigEntry-1])
		if err != nil || name > NameMax || len(p) < ConfigEntry+name {
			return h, settings[:0], ErrBad
		}
		st := Setting{PackID: p[0], Keys: keys, Name: string(p[ConfigEntry : ConfigEntry+name])}
		if !nameOK(st.Name) {
			return h, settings[:0], ErrBad
		}
		settings = append(settings, st)
		p = p[ConfigEntry+name:]
	}
	if len(p) != 0 {
		return h, settings[:0], ErrBad
	}
	return h, settings, nil
}
