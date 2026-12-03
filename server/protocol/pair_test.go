package protocol

import (
	"bytes"
	"crypto/sha256"
	"testing"

	"opentheatrecomms/server/internal/testvec"
)

func TestSHA256Vectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "sha256") {
		if got := sha256.Sum256(l.Hex("data")); !bytes.Equal(got[:], l.Hex("hash")) {
			t.Errorf("%v: %x", l, got)
		}
	}
}

func TestPairingVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "pairing") {
		basePub, err := X25519Public(l.Hex("base_priv"))
		if err != nil || !bytes.Equal(basePub, l.Hex("base_pub")) {
			t.Fatalf("%v: base public %x, %v", l, basePub, err)
		}
		packPub, _ := X25519Public(l.Hex("pack_priv"))
		if !bytes.Equal(packPub, l.Hex("pack_pub")) {
			t.Fatalf("%v: pack public %x", l, packPub)
		}
		s1, _ := X25519(l.Hex("base_priv"), packPub)
		s2, _ := X25519(l.Hex("pack_priv"), basePub)
		if !bytes.Equal(s1, l.Hex("shared")) || !bytes.Equal(s2, s1) {
			t.Fatalf("%v: shared %x %x", l, s1, s2)
		}
		key, code, err := PairDerive(s1, basePub, packPub)
		if err != nil || !bytes.Equal(key[:], l.Hex("pair_key")) || int64(code) != l.Int("code") {
			t.Fatalf("%v: key %x code %d, %v", l, key, code, err)
		}
		var net [KeyBytes]byte
		copy(net[:], l.Hex("net_key"))
		var uid [UIDBytes]byte
		copy(uid[:], l.Hex("uid"))
		netID := uint16(l.Int("net_id"))
		answer := PairAnswer(basePub, &key, &net, netID, uid)
		if !bytes.Equal(answer, l.Hex("answer")) {
			t.Fatalf("%v: answer %x", l, answer)
		}
		got, err := OpenPairAnswer(answer, &key, netID, uid)
		if err != nil || got != net {
			t.Fatalf("%v: opened %x, %v", l, got, err)
		}
		if _, err := OpenPairAnswer(answer, &key, netID+1, uid); err == nil {
			t.Errorf("%v: opened for another network", l)
		}
	}
}

func TestPairPacketVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "pairhello") {
		h := &PairHello{Version: uint8(l.Int("version")), NetID: uint16(l.Int("net_id")), Nonce: uint32(l.Int("nonce")),
			UID: uid6(t, l)}
		if !bytes.Equal(h.Encode(), l.Hex("bytes")) {
			t.Errorf("%v: %x", l, h.Encode())
		}
		if d, err := DecodePairHello(l.Hex("bytes")); err != nil || *d != *h {
			t.Errorf("%v: decoded %+v, %v", l, d, err)
		}
	}
	for _, l := range testvec.Load(t, vectors, "pairslot") {
		s := &PairSlot{Nonce: uint32(l.Int("nonce")), PackID: uint8(l.Int("pack_id")), Slot: uint8(l.Int("slot")), UID: uid6(t, l)}
		b, err := s.Encode()
		if err != nil || !bytes.Equal(b, l.Hex("bytes")) {
			t.Errorf("%v: %x, %v", l, b, err)
		}
		if d, err := DecodePairSlot(l.Hex("bytes")); err != nil || *d != *s {
			t.Errorf("%v: decoded %+v, %v", l, d, err)
		}
	}
	for _, l := range testvec.Load(t, vectors, "pairup") {
		u := &PairUp{PackID: uint8(l.Int("pack_id")), Seq: uint16(l.Int("seq"))}
		copy(u.Pub[:], l.Hex("pub"))
		b, err := u.Encode()
		if err != nil || !bytes.Equal(b, l.Hex("bytes")) {
			t.Errorf("%v: %x, %v", l, b, err)
		}
		if d, err := DecodePairUp(l.Hex("bytes")); err != nil || *d != *u {
			t.Errorf("%v: decoded %+v, %v", l, d, err)
		}
	}
	for _, l := range testvec.Load(t, vectors, "pairdown") {
		d := &PairDown{PackID: uint8(l.Int("pack_id")), Seq: uint16(l.Int("seq"))}
		if a := l.Hex("answer"); len(a) > 0 {
			d.Answer = a
		}
		b, err := d.Encode()
		if err != nil || !bytes.Equal(b, l.Hex("bytes")) {
			t.Errorf("%v: %x, %v", l, b, err)
		}
		got, err := DecodePairDown(l.Hex("bytes"))
		if err != nil || got.PackID != d.PackID || got.Seq != d.Seq || !bytes.Equal(got.Answer, d.Answer) {
			t.Errorf("%v: decoded %+v, %v", l, got, err)
		}
	}
}
