//go:build linux && arm && cgo

package native

// HasEncoderControl says whether this build has a video encoder that takes
// the fork's settings and region refreshes (D06, D13, D18): cgo/video.c's.
const HasEncoderControl = true
