package protocol

// Pairing over the air, as common/src/pair.c and the pairing packets in common/src/protocol.c
// (docs/PROTOCOL.md, "Pairing"): X25519 between the pack and a base in pairing mode, a pairing
// key and a 4-digit code from SHA-256, and the network key sealed with AES-CCM.

import (
	"crypto/aes"
	"crypto/ecdh"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/binary"
	"errors"
)

const (
	PairHelloBytes  = 14
	PairSlotBytes   = 12
	PairPubBytes    = 32
	PairUpBytes     = 4 + PairPubBytes
	PairTagBytes    = 8
	PairAnswerBytes = PairPubBytes + KeyBytes + PairTagBytes // 56
	PairCodeMax     = 9999

	pairDownAnswerFlag = 0x08
)

// PairHello: a pack in pairing mode asks, in the join slot. No tag: the pack has no key yet.
type PairHello struct {
	Version uint8
	NetID   uint16
	UID     [UIDBytes]byte
	Nonce   uint32
}

func (h *PairHello) Encode() []byte {
	out := make([]byte, PairHelloBytes)
	out[0] = PktPairHello << 4
	out[1] = h.Version
	binary.LittleEndian.PutUint16(out[2:], h.NetID)
	copy(out[4:], h.UID[:])
	binary.LittleEndian.PutUint32(out[10:], h.Nonce)
	return out
}

func DecodePairHello(b []byte) (*PairHello, error) {
	if len(b) != PairHelloBytes || b[0] != PktPairHello<<4 {
		return nil, ErrInvalid
	}
	h := &PairHello{Version: b[1], NetID: binary.LittleEndian.Uint16(b[2:]), Nonce: binary.LittleEndian.Uint32(b[10:])}
	copy(h.UID[:], b[4:10])
	return h, nil
}

// PairSlot: the base's answer to a hello, the payload of a CtrlPairSlot block in a beacon.
type PairSlot struct {
	UID    [UIDBytes]byte
	Nonce  uint32
	PackID uint8
	Slot   uint8
}

func (s *PairSlot) Encode() ([]byte, error) {
	if !packIDOK(s.PackID) || s.Slot >= MaxSlots {
		return nil, ErrInvalid
	}
	out := make([]byte, PairSlotBytes)
	copy(out, s.UID[:])
	binary.LittleEndian.PutUint32(out[6:], s.Nonce)
	out[10] = s.PackID
	out[11] = s.Slot
	return out, nil
}

func DecodePairSlot(b []byte) (*PairSlot, error) {
	if len(b) != PairSlotBytes || !packIDOK(b[10]) || b[11] >= MaxSlots {
		return nil, ErrInvalid
	}
	s := &PairSlot{Nonce: binary.LittleEndian.Uint32(b[6:]), PackID: b[10], Slot: b[11]}
	copy(s.UID[:], b[:6])
	return s, nil
}

// PairUp: the pack's public key, every frame in its pairing slot.
type PairUp struct {
	PackID uint8
	Seq    uint16
	Pub    [PairPubBytes]byte
}

func (u *PairUp) Encode() ([]byte, error) {
	if !packIDOK(u.PackID) {
		return nil, ErrInvalid
	}
	out := make([]byte, PairUpBytes)
	out[0] = PktPairUp << 4
	out[1] = u.PackID
	binary.LittleEndian.PutUint16(out[2:], u.Seq)
	copy(out[4:], u.Pub[:])
	return out, nil
}

func DecodePairUp(b []byte) (*PairUp, error) {
	if len(b) != PairUpBytes || b[0] != PktPairUp<<4 || !packIDOK(b[1]) {
		return nil, ErrInvalid
	}
	u := &PairUp{PackID: b[1], Seq: binary.LittleEndian.Uint16(b[2:])}
	copy(u.Pub[:], b[4:])
	return u, nil
}

// PairDown: the base's answer in the pairing slot, or an empty one while it works it out.
type PairDown struct {
	PackID uint8
	Seq    uint16
	Answer []byte // nil, or PairAnswerBytes
}

func (d *PairDown) Encode() ([]byte, error) {
	if !packIDOK(d.PackID) || (d.Answer != nil && len(d.Answer) != PairAnswerBytes) {
		return nil, ErrInvalid
	}
	out := make([]byte, 4, 4+PairAnswerBytes)
	out[0] = PktPairDown << 4
	if d.Answer != nil {
		out[0] |= pairDownAnswerFlag
	}
	out[1] = d.PackID
	binary.LittleEndian.PutUint16(out[2:], d.Seq)
	return append(out, d.Answer...), nil
}

func DecodePairDown(b []byte) (*PairDown, error) {
	if len(b) < 4 || b[0]>>4 != PktPairDown || b[0]&0x07 != 0 || !packIDOK(b[1]) {
		return nil, ErrInvalid
	}
	answer := b[0]&pairDownAnswerFlag != 0
	want := 4
	if answer {
		want += PairAnswerBytes
	}
	if len(b) != want {
		return nil, ErrInvalid
	}
	d := &PairDown{PackID: b[1], Seq: binary.LittleEndian.Uint16(b[2:])}
	if answer {
		d.Answer = append([]byte(nil), b[4:]...)
	}
	return d, nil
}

// X25519 is scalar * point (RFC 7748).
func X25519(scalar, point []byte) ([]byte, error) {
	priv, err := ecdh.X25519().NewPrivateKey(scalar)
	if err != nil {
		return nil, err
	}
	pub, err := ecdh.X25519().NewPublicKey(point)
	if err != nil {
		return nil, err
	}
	return priv.ECDH(pub) // refuses an all-zero result, as PairDerive does
}

// X25519Public is the public key for a private one.
func X25519Public(priv []byte) ([]byte, error) {
	k, err := ecdh.X25519().NewPrivateKey(priv)
	if err != nil {
		return nil, err
	}
	return k.PublicKey().Bytes(), nil
}

// PairDerive gives the pairing key and the code both screens show.
func PairDerive(shared, basePub, packPub []byte) (key [KeyBytes]byte, code uint16, err error) {
	if subtle.ConstantTimeCompare(shared, make([]byte, 32)) == 1 {
		return key, 0, errors.New("protocol: all-zero shared secret")
	}
	h := sha256.New()
	h.Write([]byte("OTC pair 0"))
	h.Write(shared)
	h.Write(basePub)
	h.Write(packPub)
	sum := h.Sum(nil)
	copy(key[:], sum[:KeyBytes])
	return key, uint16(binary.BigEndian.Uint32(sum[16:20]) % (PairCodeMax + 1)), nil
}

func pairNonce(netID uint16, uid [UIDBytes]byte) (nonce [13]byte, aad []byte) {
	nonce[0] = 'P'
	copy(nonce[1:7], uid[:])
	binary.LittleEndian.PutUint16(nonce[7:], netID)
	aad = binary.LittleEndian.AppendUint16(nil, netID)
	return nonce, append(aad, uid[:]...)
}

// PairAnswer is the base's answer: its public key and the network key sealed for this pack.
func PairAnswer(basePub []byte, pairKey, netKey *[KeyBytes]byte, netID uint16, uid [UIDBytes]byte) []byte {
	blk, _ := aes.NewCipher(pairKey[:])
	nonce, aad := pairNonce(netID, uid)
	sealed := append([]byte(nil), netKey[:]...)
	mac := ccmMAC(blk, nonce, aad, sealed, PairTagBytes)
	s0 := ccmCTR(blk, nonce, 0)
	var tag [PairTagBytes]byte
	subtle.XORBytes(tag[:], mac[:PairTagBytes], s0[:PairTagBytes])
	ccmCrypt(blk, nonce, sealed)
	out := append(append([]byte(nil), basePub...), sealed...)
	return append(out, tag[:]...)
}

// OpenPairAnswer is the pack's side: the network key out of an answer.
func OpenPairAnswer(answer []byte, pairKey *[KeyBytes]byte, netID uint16, uid [UIDBytes]byte) ([KeyBytes]byte, error) {
	var net [KeyBytes]byte
	if len(answer) != PairAnswerBytes {
		return net, ErrNotGenuine
	}
	blk, _ := aes.NewCipher(pairKey[:])
	nonce, aad := pairNonce(netID, uid)
	copy(net[:], answer[PairPubBytes:PairPubBytes+KeyBytes])
	ccmCrypt(blk, nonce, net[:])
	mac := ccmMAC(blk, nonce, aad, net[:], PairTagBytes)
	s0 := ccmCTR(blk, nonce, 0)
	var want [PairTagBytes]byte
	subtle.XORBytes(want[:], mac[:PairTagBytes], s0[:PairTagBytes])
	if subtle.ConstantTimeCompare(want[:], answer[PairPubBytes+KeyBytes:]) != 1 {
		return [KeyBytes]byte{}, ErrNotGenuine
	}
	return net, nil
}
