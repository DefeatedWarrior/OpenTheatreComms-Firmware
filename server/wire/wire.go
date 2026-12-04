// Package wire is what a base and the mixer server send each other over UDP, one datagram per
// cell per frame (docs/PROTOCOL.md, "Base and server").
//
// The base sends Up: what it heard in a frame's uplink slots. The server mixes and answers
// with Down: what each pack is to get in the next frame's downlink slots. Bases keep the
// frame clock; the server only follows the frame numbers it is sent. Little-endian, like the
// air protocol.
package wire

import (
	"encoding/binary"
	"errors"
)

const (
	Magic      = 0x544F // "OT" little-endian
	Version    = 1
	HdrBytes   = 12
	EntryBytes = 6  // before the audio
	MaxAudio   = 60 // protocol.AudioMaxBytes: one Opus frame, as on air
	MaxEntries = 12 // protocol.MaxSlots: one per slot
	MaxBytes   = HdrBytes + MaxEntries*(EntryBytes+MaxAudio)

	TypeUp   = 1
	TypeDown = 2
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
	RSSI     int8 // dBm
	Audio    []byte
}

// Down is what the server wants one pack to get.
type Down struct {
	PackID   uint8
	Call     bool  // someone is calling this pack
	CallerID uint8 // pack calling, 0 none
	CallKeys uint8 // keys to flash for it
	Activity uint8 // someone is talking on key n+1's channel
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
		(b[3] != TypeUp && b[3] != TypeDown) || int(b[7]) > MaxEntries {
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
		if !packOK(u.PackID) || u.Keys > 15 || u.Calls > 15 || u.Battery > 100 || len(u.Audio) > MaxAudio {
			return out[:start], ErrBad
		}
		flags := u.Keys
		if u.Reply {
			flags |= 0x10
		}
		bat := u.Battery
		if u.Charging {
			bat |= 0x80
		}
		out = append(out, u.PackID, flags, u.Calls, bat, byte(u.RSSI), byte(len(u.Audio)))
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
		if len(p) < EntryBytes || !packOK(p[0]) || p[1]&0xE0 != 0 || p[2] > 15 || p[3]&0x7F > 100 ||
			int(p[5]) > MaxAudio || len(p) < EntryBytes+int(p[5]) {
			return h, ups[:0], ErrBad
		}
		u := Up{PackID: p[0], Keys: p[1] & 0x0F, Reply: p[1]&0x10 != 0, Calls: p[2], Battery: p[3] & 0x7F,
			Charging: p[3]&0x80 != 0, RSSI: int8(p[4])}
		if p[5] > 0 {
			u.Audio = p[EntryBytes : EntryBytes+int(p[5])]
		}
		ups = append(ups, u)
		p = p[EntryBytes+int(p[5]):]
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
			(d.CallerID != 0 && !packOK(d.CallerID)) {
			return out[:start], ErrBad
		}
		var flags byte
		if d.Call {
			flags |= 0x01
		}
		out = append(out, d.PackID, flags, d.Activity, d.CallerID, d.CallKeys, byte(len(d.Audio)))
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
		if len(p) < EntryBytes || !packOK(p[0]) || p[1]&0xFE != 0 || p[2] > 15 || p[4] > 15 ||
			(p[3] != 0 && !packOK(p[3])) || int(p[5]) > MaxAudio || len(p) < EntryBytes+int(p[5]) {
			return h, downs[:0], ErrBad
		}
		d := Down{PackID: p[0], Call: p[1]&0x01 != 0, Activity: p[2], CallerID: p[3], CallKeys: p[4]}
		if p[5] > 0 {
			d.Audio = p[EntryBytes : EntryBytes+int(p[5])]
		}
		downs = append(downs, d)
		p = p[EntryBytes+int(p[5]):]
	}
	if len(p) != 0 {
		return h, downs[:0], ErrBad
	}
	return h, downs, nil
}
