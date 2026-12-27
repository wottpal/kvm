package hidrpc

import (
	"encoding/binary"
	"testing"
)

func message(t MessageType, d ...byte) Message {
	return Message{t: t, d: d}
}

// Any session holder controls these bytes; a short or inconsistent message
// must be an error, never a panic (a panic in a HID queue ends the app, D15).
func TestReportsRejectShortMessages(t *testing.T) {
	parsers := []struct {
		name  string
		t     MessageType
		min   int
		parse func(Message) error
	}{
		{"keypress", TypeKeypressReport, 2, func(m Message) error { _, err := m.KeypressReport(); return err }},
		{"keyboard", TypeKeyboardReport, 1, func(m Message) error { _, err := m.KeyboardReport(); return err }},
		{"macro", TypeKeyboardMacroReport, 5, func(m Message) error { _, err := m.KeyboardMacroReport(); return err }},
		{"pointer", TypePointerReport, 9, func(m Message) error { _, err := m.PointerReport(); return err }},
		{"mouse", TypeMouseReport, 3, func(m Message) error { _, err := m.MouseReport(); return err }},
		{"wheel", TypeWheelReport, 2, func(m Message) error { _, err := m.WheelReport(); return err }},
		{"macro state", TypeKeyboardMacroState, 2, func(m Message) error { _, err := m.KeyboardMacroState(); return err }},
	}
	for _, p := range parsers {
		t.Run(p.name, func(t *testing.T) {
			for n := 0; n < p.min; n++ {
				if err := p.parse(message(p.t, make([]byte, n)...)); err == nil {
					t.Fatalf("%d bytes: no error", n)
				}
			}
		})
	}
}

func TestKeyboardMacroReportLength(t *testing.T) {
	macro := func(steps uint32, extra int) *Message {
		d := make([]byte, 5+extra)
		binary.BigEndian.PutUint32(d[1:5], steps)
		m := message(TypeKeyboardMacroReport, d...)
		return &m
	}

	r, err := macro(2, 18).KeyboardMacroReport()
	if err != nil || len(r.Steps) != 2 {
		t.Fatalf("two steps: %d steps, %v", len(r.Steps), err)
	}
	// 954437177*9+5 is 6 modulo 2^32: with 32-bit int arithmetic (the
	// device's) a one-byte body passed the length check, then the parser
	// allocated and indexed for 954437177 steps.
	if _, err := macro(954437177, 1).KeyboardMacroReport(); err == nil {
		t.Fatal("wrapping step count accepted")
	}
	if _, err := macro(3, 18).KeyboardMacroReport(); err == nil {
		t.Fatal("step count beyond the body accepted")
	}
}

func TestWheelReport(t *testing.T) {
	tests := []struct {
		name       string
		message    Message
		wantDeltaY int8
		wantDeltaX int8
		wantErr    bool
	}{
		{
			name:       "decode positive Y, zero X",
			message:    Message{t: TypeWheelReport, d: []byte{0x01, 0x00}},
			wantDeltaY: 1,
			wantDeltaX: 0,
		},
		{
			name:       "decode negative Y as two's complement",
			message:    Message{t: TypeWheelReport, d: []byte{0xFF, 0x00}},
			wantDeltaY: -1,
			wantDeltaX: 0,
		},
		{
			name:       "decode zero",
			message:    Message{t: TypeWheelReport, d: []byte{0x00, 0x00}},
			wantDeltaY: 0,
			wantDeltaX: 0,
		},
		{
			name:       "decode positive X, zero Y",
			message:    Message{t: TypeWheelReport, d: []byte{0x00, 0x01}},
			wantDeltaY: 0,
			wantDeltaX: 1,
		},
		{
			name:       "decode negative X as two's complement",
			message:    Message{t: TypeWheelReport, d: []byte{0x00, 0xFF}},
			wantDeltaY: 0,
			wantDeltaX: -1,
		},
		{
			name:       "decode both axes",
			message:    Message{t: TypeWheelReport, d: []byte{0x02, 0xFE}},
			wantDeltaY: 2,
			wantDeltaX: -2,
		},
		{
			name:    "wrong message type",
			message: Message{t: TypeMouseReport, d: []byte{0x01, 0x02}},
			wantErr: true,
		},
		{
			name:    "empty payload",
			message: Message{t: TypeWheelReport, d: []byte{}},
			wantErr: true,
		},
		{
			name:    "payload too short",
			message: Message{t: TypeWheelReport, d: []byte{0x01}},
			wantErr: true,
		},
		{
			name:    "payload too long",
			message: Message{t: TypeWheelReport, d: []byte{0x01, 0x02, 0x03}},
			wantErr: true,
		},
	}

	for _, tt := range tests {
		t.Run(tt.name, func(t *testing.T) {
			got, err := tt.message.WheelReport()
			if tt.wantErr {
				if err == nil {
					t.Fatalf("WheelReport() expected error, got nil (deltaY=%d, deltaX=%d)", got.DeltaY, got.DeltaX)
				}
				return
			}
			if err != nil {
				t.Fatalf("WheelReport() unexpected error: %v", err)
			}
			if got.DeltaY != tt.wantDeltaY {
				t.Fatalf("WheelReport() DeltaY = %d, want %d", got.DeltaY, tt.wantDeltaY)
			}
			if got.DeltaX != tt.wantDeltaX {
				t.Fatalf("WheelReport() DeltaX = %d, want %d", got.DeltaX, tt.wantDeltaX)
			}
		})
	}
}

func TestTypeText(t *testing.T) {
	message := Message{t: TypeTypeText, d: append([]byte{TypeTextPaste | TypeTextLast, 0x07, 0x00, 0x14}, "é\n"...)}
	got, err := message.TypeText()
	if err != nil {
		t.Fatal(err)
	}
	if want := (TypeText{Paste: true, Last: true, Run: 7, Delay: 20, Text: "é\n"}); got != want {
		t.Errorf("TypeText() = %+v, want %+v", got, want)
	}

	for name, message := range map[string]Message{
		"wrong message type": {t: TypeKeyboardMacroReport, d: []byte{0x00, 0x00, 0x14, 'a'}},
		"payload too short":  {t: TypeTypeText, d: []byte{0x00, 0x00, 0x00}},
		"invalid UTF-8":      {t: TypeTypeText, d: []byte{0x00, 0x00, 0x00, 0x14, 0xff}},
	} {
		if _, err := message.TypeText(); err == nil {
			t.Errorf("%s: TypeText() expected error, got nil", name)
		}
	}
}
