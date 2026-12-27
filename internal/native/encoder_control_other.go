//go:build !linux || !arm || !cgo

package native

// HasEncoderControl: see encoder_control_arm.go. Another board's video
// backend sets it once it carries out VideoSetEncoderParams and
// VideoRefreshRegions (PORTING.md).
const HasEncoderControl = false
