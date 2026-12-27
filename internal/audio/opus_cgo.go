//go:build linux && arm && cgo

package audio

/*
#cgo CFLAGS: -I${SRCDIR}/../native/cgo/include/opus
#cgo LDFLAGS: ${SRCDIR}/../native/cgo/lib/libopus.a -lm

#include <opus.h>

// opus_encoder_ctl is variadic; one wrapper sets everything (D14).
static int jk_opus_configure(OpusEncoder *enc, int bitrate, int complexity) {
	int err = opus_encoder_ctl(enc, OPUS_SET_BITRATE(bitrate));
	if (err == OPUS_OK) err = opus_encoder_ctl(enc, OPUS_SET_VBR(1));
	if (err == OPUS_OK) err = opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(complexity));
	if (err == OPUS_OK) err = opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
	return err;
}
*/
import "C"

import (
	"errors"
	"fmt"
	"runtime"
	"unsafe"
)

// HasOpus says whether this build encodes and decodes Opus: only the ARM
// build links libopus. Without it, sound uses upstream's codecs (D22).
const HasOpus = true

// OpusEncoder encodes 48 kHz stereo 16-bit PCM frames (D14). Restricted low
// delay: CELT only, 5 ms of look-ahead instead of 26.5, and a remote
// computer's sound is mostly music and system sounds rather than speech.
type OpusEncoder struct {
	enc *C.OpusEncoder
	out []byte
}

const (
	opusBitrate    = 128000
	opusComplexity = 3
	opusMaxPacket  = 1500
)

func NewOpusEncoder() (*OpusEncoder, error) {
	var err C.int
	enc := C.opus_encoder_create(C.opus_int32(CaptureSampleRate), C.int(CaptureChannels), C.OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err)
	if err != C.OPUS_OK || enc == nil {
		return nil, fmt.Errorf("opus_encoder_create: %d", int(err))
	}
	if rc := C.jk_opus_configure(enc, C.int(opusBitrate), C.int(opusComplexity)); rc != C.OPUS_OK {
		C.opus_encoder_destroy(enc)
		return nil, fmt.Errorf("opus_encoder_ctl: %d", int(rc))
	}
	return &OpusEncoder{enc: enc, out: make([]byte, opusMaxPacket)}, nil
}

// Encode encodes one CaptureFrameSize frame of interleaved stereo samples.
// The returned slice is reused by the next call.
func (e *OpusEncoder) Encode(pcm []int16) ([]byte, error) {
	n := C.opus_encode(e.enc, (*C.opus_int16)(unsafe.Pointer(&pcm[0])), C.int(CaptureFrameSize),
		(*C.uchar)(unsafe.Pointer(&e.out[0])), C.opus_int32(len(e.out)))
	if n < 0 {
		return nil, fmt.Errorf("opus_encode: %d", int(n))
	}
	return e.out[:n], nil
}

func (e *OpusEncoder) Close() {
	if e.enc != nil {
		C.opus_encoder_destroy(e.enc)
		e.enc = nil
	}
}

// OpusDecoder decodes the browser's microphone (D14): the media line that
// carries the speaker's Opus carries the microphone in the same codec. It
// decodes to the microphone's rate, 16 kHz mono, whatever was encoded.
type OpusDecoder struct{ dec *C.OpusDecoder }

func NewOpusDecoder() (*OpusDecoder, error) {
	var err C.int
	dec := C.opus_decoder_create(C.opus_int32(MicSampleRate), 1, &err)
	if err != C.OPUS_OK || dec == nil {
		return nil, fmt.Errorf("opus_decoder_create: %d", int(err))
	}
	d := &OpusDecoder{dec: dec}
	// It lives as long as its microphone, which has no close for it.
	runtime.AddCleanup(d, func(dec *C.OpusDecoder) { C.opus_decoder_destroy(dec) }, dec)
	return d, nil
}

// Decode decodes one packet into pcm (OpusMaxFrame samples) and returns the
// number of samples.
func (d *OpusDecoder) Decode(pcm []int16, packet []byte) (int, error) {
	if len(packet) == 0 || len(pcm) == 0 {
		return 0, errors.New("opus_decode: nothing to decode")
	}
	n := C.opus_decode(d.dec, (*C.uchar)(unsafe.Pointer(&packet[0])), C.opus_int32(len(packet)),
		(*C.opus_int16)(unsafe.Pointer(&pcm[0])), C.int(len(pcm)), 0)
	runtime.KeepAlive(d)
	if n < 0 {
		return 0, fmt.Errorf("opus_decode: %d", int(n))
	}
	return int(n), nil
}
