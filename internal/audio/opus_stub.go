//go:build !linux || !arm || !cgo

package audio

import "errors"

// HasOpus: see opus_cgo.go.
const HasOpus = false

// OpusEncoder needs libopus, which the native build compiles for the device
// only (D14); other builds (CI's host tests and lint) get this stub.
type OpusEncoder struct{}

var errOpusUnavailable = errors.New("opus is not available for this build")

func NewOpusEncoder() (*OpusEncoder, error) { return nil, errOpusUnavailable }

func (*OpusEncoder) Encode([]int16) ([]byte, error) { return nil, errOpusUnavailable }

func (*OpusEncoder) Close() {}

type OpusDecoder struct{}

func NewOpusDecoder() (*OpusDecoder, error) { return nil, errOpusUnavailable }

func (*OpusDecoder) Decode([]int16, []byte) (int, error) { return 0, errOpusUnavailable }
