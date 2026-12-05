#pragma once

// One picojpeg decode at a time.
//
// picojpeg keeps its whole decoder state in a single global context, and pjpeg_decode_init() frees whatever
// context is already there. Two tasks decoding at once (the library indexer making a new book's thumbnail
// while Home or the Library draws another cover, say) therefore free each other's state mid-decode: the
// result is a garbled image that gets saved as the book's thumbnail or cached drawing, or a restart.
//
// Open a session before pjpeg_decode_init() and keep it for the whole decode. It waits for any other task's
// decode to finish (feeding the task watchdog while it waits), and releases the decoder when it goes out of
// scope. It nests, so a decode inside another on the same task is fine. If the decoder stays busy for
// kWaitMs (its owner was deleted mid-decode), ok() is false and the caller must not decode: failing one
// image beats hanging the reader or corrupting another image.
class PicoJpegSession {
 public:
  static constexpr unsigned long kWaitMs = 30000;

  PicoJpegSession();
  ~PicoJpegSession();
  PicoJpegSession(const PicoJpegSession&) = delete;
  PicoJpegSession& operator=(const PicoJpegSession&) = delete;

  bool ok() const { return held_; }

 private:
  bool held_ = false;
};
