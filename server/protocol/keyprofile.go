package protocol

import "strconv"

// Key profiles: what each talk key does. The payload of a CtrlKeyProfile message; the
// server's Config datagram carries the same bytes, so a base passes them on as they come.
// One byte per key, key 1 first: the channel (0..15) in bits 0-3, talks on it (bit 4),
// listens to it (bit 5); bits 6-7 are zero.
const (
	KeyProfileBytes = NumKeys
	Channels        = 16

	keyChannel = 0x0f
	keyTalk    = 0x10
	keyListen  = 0x20
)

// KeyProfile is what one talk key does. A key that neither talks nor listens has no channel.
type KeyProfile struct {
	Channel uint8 // 0..15, shown as 1..16
	Talk    bool
	Listen  bool
}

// DefaultKeyProfile is what a pack uses until it is given a profile: key n talks and listens
// on channel n-1.
var DefaultKeyProfile = [NumKeys]KeyProfile{{0, true, true}, {1, true, true}, {2, true, true}, {3, true, true}}

// String: "5" talks and listens on channel 5, "5 listen" or "5 talk" does only that, "-" has
// no channel.
func (k KeyProfile) String() string {
	ch := strconv.Itoa(int(k.Channel) + 1)
	switch {
	case k.Talk && k.Listen:
		return ch
	case k.Listen:
		return ch + " listen"
	case k.Talk:
		return ch + " talk"
	}
	return "-"
}

// AppendKeyProfile appends a pack's four keys as KeyProfileBytes bytes. It refuses a channel
// over 15.
func AppendKeyProfile(out []byte, keys *[NumKeys]KeyProfile) ([]byte, error) {
	for _, k := range keys {
		if k.Channel >= Channels {
			return out, ErrInvalid
		}
	}
	for _, k := range keys {
		b := k.Channel
		if k.Talk {
			b |= keyTalk
		}
		if k.Listen {
			b |= keyListen
		}
		out = append(out, b)
	}
	return out, nil
}

// DecodeKeyProfile reads KeyProfileBytes bytes; any other length, or bits 6-7 set, is refused.
func DecodeKeyProfile(b []byte) ([NumKeys]KeyProfile, error) {
	var keys [NumKeys]KeyProfile
	if len(b) != KeyProfileBytes {
		return keys, ErrInvalid
	}
	for k, v := range b {
		if v&^(keyChannel|keyTalk|keyListen) != 0 {
			return [NumKeys]KeyProfile{}, ErrInvalid
		}
		keys[k] = KeyProfile{Channel: v & keyChannel, Talk: v&keyTalk != 0, Listen: v&keyListen != 0}
	}
	return keys, nil
}
