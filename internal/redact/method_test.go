package redact

import "testing"

// What a user copied reaches no log line, whatever the parameter is called;
// another method's "text" is a setting and stays.
func TestMethodParamsMasksClipboardText(t *testing.T) {
	got := MethodParams("guestClipboardSet", map[string]any{"text": "hunter2"})
	if got["text"] != Mask {
		t.Fatalf("clipboard text logged: %v", got)
	}
	if got := MethodParams("setDisplayRotation", map[string]any{"text": "90"}); got["text"] != "90" {
		t.Fatalf("a setting was masked: %v", got)
	}
	got = MethodParams("guestClipboardSet", map[string]any{"text": "x", "password": "y"})
	if got["text"] != Mask || got["password"] != Mask {
		t.Fatalf("secrets kept: %v", got)
	}
	if MethodParams("guestClipboardSet", nil) != nil {
		t.Fatal("nil params")
	}
}
