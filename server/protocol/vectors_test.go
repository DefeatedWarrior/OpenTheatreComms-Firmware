package protocol

// These tests read the vectors the C protocol library writes (common/test/gen_vectors.c),
// so the server and the firmware agree byte for byte.

import (
	"bytes"
	"reflect"
	"testing"

	"opentheatrecomms/server/internal/testvec"
)

const vectors = "../../common/testdata/vectors.txt"

func ctrlOf(l testvec.Line) *Ctrl {
	if !l.Bool("has_ctrl") {
		return nil
	}
	return &Ctrl{Type: uint8(l.Int("ctrl_type")), Data: l.Hex("ctrl")}
}

// normCtrl makes an empty payload compare equal whether it is nil or zero-length.
func normCtrl(c *Ctrl) *Ctrl {
	if c != nil && len(c.Data) == 0 {
		return &Ctrl{Type: c.Type}
	}
	return c
}

func key16(t *testing.T, l testvec.Line) *[KeyBytes]byte {
	var k [KeyBytes]byte
	b := l.Hex("key")
	if len(b) != KeyBytes {
		t.Fatalf("%v: key is %d bytes", l, len(b))
	}
	copy(k[:], b)
	return &k
}

func uid6(t *testing.T, l testvec.Line) [UIDBytes]byte {
	var u [UIDBytes]byte
	b := l.Hex("uid")
	if len(b) != UIDBytes {
		t.Fatalf("%v: uid is %d bytes", l, len(b))
	}
	copy(u[:], b)
	return u
}

func TestUplinkVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "uplink") {
		want := &Uplink{
			PackID: uint8(l.Int("pack_id")), Seq: uint16(l.Int("seq")),
			KeyMask: uint8(l.Int("key_mask")), CallMask: uint8(l.Int("call_mask")), Reply: l.Bool("reply"),
			Battery: uint8(l.Int("battery")), Charging: l.Bool("charging"), Loss: uint8(l.Int("loss")),
			RSSIStep: uint8(l.Int("rssi")), CtrlSeq: uint8(l.Int("ctrl_seq")), CtrlAck: uint8(l.Int("ctrl_ack")),
			Ctrl: ctrlOf(l), Audio: l.Hex("audio"),
		}
		wire := l.Hex("bytes")
		got, err := want.Encode()
		if len(wire) == 0 { // C refused it (over the packet cap): so must Go
			if err == nil {
				t.Errorf("%v: encode gave %x; C refused it", l, got)
			}
			continue
		}
		if err != nil || !bytes.Equal(got, wire) {
			t.Errorf("%v: encode gave %x, %v; C gave %x", l, got, err, wire)
			continue
		}
		back, err := DecodeUplink(wire)
		if err != nil {
			t.Errorf("%v: decode: %v", l, err)
			continue
		}
		back.Ctrl, want.Ctrl = normCtrl(back.Ctrl), normCtrl(want.Ctrl)
		if !reflect.DeepEqual(back, want) {
			t.Errorf("%v: decoded %+v, want %+v", l, back, want)
		}
		if Type(wire) != PktUplink {
			t.Errorf("%v: Type() = %d", l, Type(wire))
		}
	}
}

func TestDownlinkVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "downlink") {
		want := &Downlink{
			PackID: uint8(l.Int("pack_id")), Seq: uint16(l.Int("seq")), Call: l.Bool("call"),
			CallerID: uint8(l.Int("caller")), CallKeys: uint8(l.Int("call_keys")),
			Activity: uint8(l.Int("activity")), Loss: uint8(l.Int("loss")), RSSIStep: uint8(l.Int("rssi")),
			CtrlSeq: uint8(l.Int("ctrl_seq")), CtrlAck: uint8(l.Int("ctrl_ack")), Ctrl: ctrlOf(l),
			Audio: l.Hex("audio"),
		}
		wire := l.Hex("bytes")
		got, err := want.Encode()
		if len(wire) == 0 { // C refused it (over the packet cap): so must Go
			if err == nil {
				t.Errorf("%v: encode gave %x; C refused it", l, got)
			}
			continue
		}
		if err != nil || !bytes.Equal(got, wire) {
			t.Errorf("%v: encode gave %x, %v; C gave %x", l, got, err, wire)
			continue
		}
		back, err := DecodeDownlink(wire)
		if err != nil {
			t.Errorf("%v: decode: %v", l, err)
			continue
		}
		back.Ctrl, want.Ctrl = normCtrl(back.Ctrl), normCtrl(want.Ctrl)
		if !reflect.DeepEqual(back, want) {
			t.Errorf("%v: decoded %+v, want %+v", l, back, want)
		}
	}
}

func TestBeaconVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "beacon") {
		lay := Layout{
			BeaconUS: uint16(l.Int("beacon_us")), JoinUS: uint16(l.Int("join_us")), UpUS: uint16(l.Int("up_us")),
			GapUS: uint16(l.Int("gap_us")), DownUS: uint16(l.Int("down_us")), NSlots: uint8(l.Int("n_slots")),
		}
		if lay.Valid() != l.Bool("valid") {
			t.Errorf("%v: Valid() = %v", l, lay.Valid())
		}
		if lay.TotalUS() != uint32(l.Int("total_us")) || lay.MaxSlotPairs() != uint8(l.Int("max_slots")) {
			t.Errorf("%v: total %d, max slots %d", l, lay.TotalUS(), lay.MaxSlotPairs())
		}
		if lay.NSlots > 0 && (lay.UpStartUS(lay.NSlots-1) != uint32(l.Int("last_up_us")) ||
			lay.DownStartUS(lay.NSlots-1) != uint32(l.Int("last_down_us"))) {
			t.Errorf("%v: last up %d, last down %d", l, lay.UpStartUS(lay.NSlots-1), lay.DownStartUS(lay.NSlots-1))
		}
		if !l.Bool("valid") {
			continue
		}
		want := &Beacon{
			JoinOpen: l.Bool("join_open"), Server: l.Bool("server"), NoServer: l.Bool("no_server"),
			Version: uint8(l.Int("version")), NetID: uint16(l.Int("net_id")), CellID: uint8(l.Int("cell_id")),
			Frame: uint32(l.Uint("frame")), Layout: lay, SlotPack: l.Hex("slots"), Ctrl: ctrlOf(l),
		}
		if want.SlotPack == nil {
			want.SlotPack = []uint8{}
		}
		wire := l.Hex("bytes")
		got, err := want.Encode()
		if len(wire) == 0 { // C refused it (over the packet cap): so must Go
			if err == nil {
				t.Errorf("%v: encode gave %x; C refused it", l, got)
			}
			continue
		}
		if err != nil || !bytes.Equal(got, wire) {
			t.Errorf("%v: encode gave %x, %v; C gave %x", l, got, err, wire)
			continue
		}
		back, err := DecodeBeacon(wire)
		if err != nil {
			t.Errorf("%v: decode: %v", l, err)
			continue
		}
		back.Ctrl, want.Ctrl = normCtrl(back.Ctrl), normCtrl(want.Ctrl)
		if !reflect.DeepEqual(back, want) {
			t.Errorf("%v: decoded %+v, want %+v", l, back, want)
		}
	}
}

func TestJoinVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "joinreq") {
		key, frame := key16(t, l), uint32(l.Uint("frame"))
		r := &JoinReq{Version: uint8(l.Int("version")), NetID: uint16(l.Int("net_id")), UID: uid6(t, l),
			Nonce: uint32(l.Uint("nonce"))}
		wire := l.Hex("bytes")
		if got := r.Encode(key, frame); !bytes.Equal(got, wire) {
			t.Errorf("%v: encode gave %x; C gave %x", l, got, wire)
		}
		back, err := DecodeJoinReq(wire)
		if err != nil || *back != *r {
			t.Errorf("%v: decoded %+v, %v", l, back, err)
		}
		if !VerifyJoinReq(wire, key, frame) {
			t.Errorf("%v: tag does not verify", l)
		}
		// A replay in another frame, or a pack with a different key, must fail.
		if VerifyJoinReq(wire, key, frame+1) {
			t.Errorf("%v: verifies in the wrong frame", l)
		}
		wrong := *key
		wrong[0] ^= 1
		if VerifyJoinReq(wire, &wrong, frame) {
			t.Errorf("%v: verifies with the wrong key", l)
		}
	}
	for _, l := range testvec.Load(t, vectors, "joinack") {
		key, nonce := key16(t, l), uint32(l.Uint("nonce"))
		a := &JoinAck{UID: uid6(t, l), PackID: uint8(l.Int("pack_id")), Slot: uint8(l.Int("slot"))}
		wire := l.Hex("bytes")
		got, err := a.Encode(key, nonce)
		if err != nil || !bytes.Equal(got, wire) {
			t.Errorf("%v: encode gave %x, %v; C gave %x", l, got, err, wire)
		}
		back, err := DecodeJoinAck(wire)
		if err != nil || *back != *a {
			t.Errorf("%v: decoded %+v, %v", l, back, err)
		}
		if !VerifyJoinAck(wire, key, nonce) || VerifyJoinAck(wire, key, nonce+1) {
			t.Errorf("%v: tag check wrong", l)
		}
	}
}

func TestHopVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "hop") {
		seed, n, first := uint32(l.Uint("seed")), uint8(l.Int("n")), uint32(l.Uint("first_frame"))
		want := l.Hex("channels")
		for i, ch := range want {
			if got := HopChannel(seed, first+uint32(i), n); got != ch {
				t.Errorf("%v: frame %d: channel %d, C says %d", l, first+uint32(i), got, ch)
				break
			}
		}
	}
}

func TestSipHashVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "siphash") {
		if got := SipHash24(key16(t, l), l.Hex("msg")); got != l.HexUint("hash") {
			t.Errorf("%v: %016x, C says %s", l, got, l.Str("hash"))
		}
	}
}

func TestRSSIVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "rssi") {
		step := RSSIToStep(int(l.Int("dbm")))
		if step != uint8(l.Int("step")) || StepToRSSI(step) != int(l.Int("back")) {
			t.Errorf("%v: step %d, back %d", l, step, StepToRSSI(step))
		}
	}
}

// Every vector, cut short or with a byte changed, must be refused or parsed, never panic.
func TestDecodersSurviveDamage(t *testing.T) {
	var all [][]byte
	for _, kind := range []string{"uplink", "downlink", "beacon", "joinreq"} {
		for _, l := range testvec.Load(t, vectors, kind) {
			all = append(all, l.Hex("bytes"))
		}
	}
	decode := func(b []byte) {
		_, _ = DecodeUplink(b)
		_, _ = DecodeDownlink(b)
		_, _ = DecodeBeacon(b)
		_, _ = DecodeJoinReq(b)
		_, _ = DecodeJoinAck(b)
		_ = Type(b)
	}
	for _, w := range all {
		for n := 0; n < len(w); n++ {
			decode(w[:n])
		}
		for i := range w {
			for _, x := range []byte{0x01, 0x80, 0xff} {
				d := append([]byte(nil), w...)
				d[i] ^= x
				decode(d)
			}
		}
	}
}

func FuzzDecode(f *testing.F) {
	for _, kind := range []string{"uplink", "downlink", "beacon", "joinreq"} {
		for _, l := range testvec.Load(f, vectors, kind) {
			f.Add(l.Hex("bytes"))
		}
	}
	f.Fuzz(func(t *testing.T, b []byte) {
		// Anything that decodes must encode back to the same bytes, except for what the
		// protocol says a receiver normalises: the unused flag bit (sent as 0, ignored when
		// received) and an uplink battery reading over 100 % (clamped).
		canon := func(typ int) []byte {
			c := append([]byte(nil), b...)
			if typ == PktUplink || typ == PktDownlink {
				c[0] &^= 0x1
			}
			if typ == PktUplink && c[5]&0x7f > 100 {
				c[5] = c[5]&0x80 | 100
			}
			return c
		}
		if u, err := DecodeUplink(b); err == nil {
			if again, err := u.Encode(); err != nil || !bytes.Equal(again, canon(PktUplink)) {
				t.Errorf("uplink %x re-encodes as %x, %v", b, again, err)
			}
		}
		if d, err := DecodeDownlink(b); err == nil {
			if again, err := d.Encode(); err != nil || !bytes.Equal(again, canon(PktDownlink)) {
				t.Errorf("downlink %x re-encodes as %x, %v", b, again, err)
			}
		}
		if bc, err := DecodeBeacon(b); err == nil {
			if again, err := bc.Encode(); err != nil || !bytes.Equal(again, b) {
				t.Errorf("beacon %x re-encodes as %x, %v", b, again, err)
			}
		}
	})
}

func TestSessionKeyVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "session") {
		var net [KeyBytes]byte
		copy(net[:], l.Hex("net"))
		got := SessionKey(&net, uid6(t, l), uint32(l.Int("nonce")), uint32(l.Int("frame")), uint8(l.Int("pack_id")))
		if !bytes.Equal(got[:], l.Hex("key")) {
			t.Errorf("%v: session key %x", l, got)
		}
	}
}

func TestSealVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "seal") {
		ctx := PktCtx{Dir: uint8(l.Int("dir")), PackID: uint8(l.Int("pack_id")), Frame: uint32(l.Int("frame")),
			NetID: uint16(l.Int("net_id")), CellID: uint8(l.Int("cell_id"))}
		key := key16(t, l)
		got, err := Seal(key, ctx, l.Hex("plain"))
		if err != nil || !bytes.Equal(got, l.Hex("bytes")) {
			t.Fatalf("%v: sealed %x, %v", l, got, err)
		}
		plain, err := Open(key, ctx, got)
		if err != nil || !bytes.Equal(plain, l.Hex("plain")) {
			t.Fatalf("%v: opened %x, %v", l, plain, err)
		}
		bad := append([]byte(nil), got...)
		bad[len(bad)/2] ^= 1
		if _, err := Open(key, ctx, bad); err == nil {
			t.Errorf("%v: a changed packet was accepted", l)
		}
		ctx.Frame++
		if _, err := Open(key, ctx, got); err == nil {
			t.Errorf("%v: accepted in another frame", l)
		}
	}
}

func TestBeaconSealVectors(t *testing.T) {
	for _, l := range testvec.Load(t, vectors, "bcnseal") {
		key := key16(t, l)
		got := SealBeacon(key, l.Hex("plain"))
		if !bytes.Equal(got, l.Hex("bytes")) {
			t.Fatalf("%v: sealed %x", l, got)
		}
		if plain, err := OpenBeacon(key, got); err != nil || !bytes.Equal(plain, l.Hex("plain")) {
			t.Fatalf("%v: opened %x, %v", l, plain, err)
		}
	}
}

func TestKeyProfileVectors(t *testing.T) {
	good := testvec.Load(t, vectors, "keyprofile")
	if len(good) == 0 {
		t.Fatal("no keyprofile vectors")
	}
	for _, l := range good {
		var want [NumKeys]KeyProfile
		ch := l.Hex("channels")
		talk, listen := l.Int("talk"), l.Int("listen")
		for k := range want {
			want[k] = KeyProfile{Channel: ch[k], Talk: talk&(1<<k) != 0, Listen: listen&(1<<k) != 0}
		}
		wire := l.Hex("bytes")
		got, err := AppendKeyProfile(nil, &want)
		if err != nil || !bytes.Equal(got, wire) {
			t.Errorf("%v: encode gave %x, %v; C gave %x", l, got, err, wire)
		}
		back, err := DecodeKeyProfile(wire)
		if err != nil || back != want {
			t.Errorf("%v: decoded %v, %v; want %v", l, back, err, want)
		}
	}
	bad := testvec.Load(t, vectors, "keyprofilebad")
	if len(bad) == 0 {
		t.Fatal("no keyprofilebad vectors")
	}
	for _, l := range bad {
		if keys, err := DecodeKeyProfile(l.Hex("bytes")); err == nil {
			t.Errorf("%v: decoded %v; C refused it", l, keys)
		}
	}
}

func TestKeyProfile(t *testing.T) {
	b, err := AppendKeyProfile(nil, &DefaultKeyProfile)
	if err != nil || !bytes.Equal(b, []byte{0x30, 0x31, 0x32, 0x33}) {
		t.Fatalf("default: %x %v", b, err)
	}
	keys := DefaultKeyProfile
	keys[3].Channel = Channels
	if _, err := AppendKeyProfile(nil, &keys); err == nil {
		t.Error("channel 17 encoded")
	}
	for _, c := range []struct {
		k    KeyProfile
		want string
	}{{KeyProfile{4, true, true}, "5"}, {KeyProfile{15, false, true}, "16 listen"},
		{KeyProfile{0, true, false}, "1 talk"}, {KeyProfile{7, false, false}, "-"}} {
		if got := c.k.String(); got != c.want {
			t.Errorf("%+v: %q, want %q", c.k, got, c.want)
		}
	}
}
