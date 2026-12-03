package protocol

// Packet protection, as common/src/crypto.c (docs/PROTOCOL.md, "Security"):
// beacons carry a 4-byte network-key SipHash tag; uplinks and downlinks are AES-128-CCM with
// a 4-byte tag, the 8-byte header authenticated but readable, the rest encrypted, under a
// session key made at each join.

import (
	"crypto/aes"
	"crypto/cipher"
	"crypto/subtle"
	"encoding/binary"
	"errors"
)

// Direction of a packet, for its nonce.
const (
	DirUp   = 0
	DirDown = 1
)

const ccmTagBytes = TagBytes

// ErrNotGenuine: a packet whose tag does not check out (forged, damaged, or another key).
var ErrNotGenuine = errors.New("protocol: packet not genuine")

// PktCtx is where a packet sits, which makes its nonce.
type PktCtx struct {
	Dir    uint8
	PackID uint8
	Frame  uint32
	NetID  uint16
	CellID uint8
}

func (c PktCtx) nonce() [13]byte {
	var n [13]byte
	n[0] = c.Dir
	n[1] = c.PackID
	binary.LittleEndian.PutUint32(n[2:], c.Frame)
	binary.LittleEndian.PutUint16(n[6:], c.NetID)
	n[8] = c.CellID
	return n
}

// SessionKey is the key for one join: AES with the network key over
// 'S' | uid | nonce (LE) | frame (LE) | pack ID.
func SessionKey(netKey *[KeyBytes]byte, uid [UIDBytes]byte, nonce, frame uint32, packID uint8) [KeyBytes]byte {
	var b, out [16]byte
	b[0] = 'S'
	copy(b[1:7], uid[:])
	binary.LittleEndian.PutUint32(b[7:], nonce)
	binary.LittleEndian.PutUint32(b[11:], frame)
	b[15] = packID
	blk, _ := aes.NewCipher(netKey[:])
	blk.Encrypt(out[:], b[:])
	return out
}

// ccm: NIST SP 800-38C with a 13-byte nonce, a 2-byte length field and an m-byte tag.
func ccmMAC(blk cipher.Block, nonce [13]byte, aad, msg []byte, m int) [16]byte {
	var x, b [16]byte
	flags := byte((m-2)/2<<3) | 1
	if len(aad) > 0 {
		flags |= 0x40
	}
	b[0] = flags
	copy(b[1:14], nonce[:])
	binary.BigEndian.PutUint16(b[14:], uint16(len(msg)))
	blk.Encrypt(x[:], b[:])
	mix := func(data []byte) {
		for i := 0; i < len(data); i += 16 {
			end := i + 16
			if end > len(data) {
				end = len(data)
			}
			subtle.XORBytes(x[:end-i], x[:end-i], data[i:end])
			blk.Encrypt(x[:], x[:])
		}
	}
	if len(aad) > 0 {
		a := make([]byte, 2, 2+len(aad))
		binary.BigEndian.PutUint16(a, uint16(len(aad)))
		mix(append(a, aad...))
	}
	mix(msg)
	return x
}

func ccmCTR(blk cipher.Block, nonce [13]byte, i uint16) [16]byte {
	var b, out [16]byte
	b[0] = 1
	copy(b[1:14], nonce[:])
	binary.BigEndian.PutUint16(b[14:], i)
	blk.Encrypt(out[:], b[:])
	return out
}

func ccmCrypt(blk cipher.Block, nonce [13]byte, data []byte) {
	for i := 0; i < len(data); i += 16 {
		ks := ccmCTR(blk, nonce, uint16(i/16+1))
		end := i + 16
		if end > len(data) {
			end = len(data)
		}
		subtle.XORBytes(data[i:end], data[i:end], ks[:end-i])
	}
}

// Seal protects an encoded uplink or downlink: header readable, the rest encrypted, tag
// appended. It returns a new slice.
func Seal(session *[KeyBytes]byte, ctx PktCtx, plain []byte) ([]byte, error) {
	if len(plain) < HdrBytes || len(plain)+TagBytes > PktMaxBytes {
		return nil, errors.New("protocol: packet length out of range to seal")
	}
	blk, _ := aes.NewCipher(session[:])
	n := ctx.nonce()
	out := make([]byte, len(plain), len(plain)+TagBytes)
	copy(out, plain)
	mac := ccmMAC(blk, n, out[:HdrBytes], out[HdrBytes:], ccmTagBytes)
	s0 := ccmCTR(blk, n, 0)
	var tag [ccmTagBytes]byte
	subtle.XORBytes(tag[:], mac[:ccmTagBytes], s0[:ccmTagBytes])
	ccmCrypt(blk, n, out[HdrBytes:])
	return append(out, tag[:]...), nil
}

// Open checks and decrypts a sealed packet, returning the plain packet.
func Open(session *[KeyBytes]byte, ctx PktCtx, sealed []byte) ([]byte, error) {
	if len(sealed) < HdrBytes+TagBytes || len(sealed) > PktMaxBytes {
		return nil, ErrNotGenuine
	}
	blk, _ := aes.NewCipher(session[:])
	n := ctx.nonce()
	plainLen := len(sealed) - TagBytes
	out := make([]byte, plainLen)
	copy(out, sealed[:plainLen])
	ccmCrypt(blk, n, out[HdrBytes:])
	mac := ccmMAC(blk, n, out[:HdrBytes], out[HdrBytes:], ccmTagBytes)
	s0 := ccmCTR(blk, n, 0)
	var want [ccmTagBytes]byte
	subtle.XORBytes(want[:], mac[:ccmTagBytes], s0[:ccmTagBytes])
	if subtle.ConstantTimeCompare(want[:], sealed[plainLen:]) != 1 {
		return nil, ErrNotGenuine
	}
	return out, nil
}

// SealBeacon appends the network-key tag to an encoded beacon.
func SealBeacon(netKey *[KeyBytes]byte, plain []byte) []byte {
	out := make([]byte, len(plain), len(plain)+TagBytes)
	copy(out, plain)
	return binary.LittleEndian.AppendUint32(out, MAC32(netKey, plain))
}

// OpenBeacon checks a beacon's tag and returns the beacon without it.
func OpenBeacon(netKey *[KeyBytes]byte, sealed []byte) ([]byte, error) {
	if len(sealed) <= TagBytes {
		return nil, ErrNotGenuine
	}
	plain := sealed[:len(sealed)-TagBytes]
	var want [TagBytes]byte
	binary.LittleEndian.PutUint32(want[:], MAC32(netKey, plain))
	if subtle.ConstantTimeCompare(want[:], sealed[len(plain):]) != 1 {
		return nil, ErrNotGenuine
	}
	return plain, nil
}
