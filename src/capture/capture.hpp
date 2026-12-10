#pragma once

#include "encode/image.hpp"
#include "geometry.hpp"

#include <functional>
#include <memory>
#include <string>

// What to record, expressed in the overlay's logical coordinate space.
struct CaptureTarget {
    Rect region;                 // recording area inside the overlay
    int overlay_width = 0;       // logical size of the overlay (= its output)
    int overlay_height = 0;
    bool has_output_position = false; // global logical position of that output
    int output_x = 0, output_y = 0;
    bool cursor = true;
    std::string restore_token;   // portal: skip the screen picker if possible
};

class Capture {
public:
    // Called exactly once, from any thread.
    using ReadyFn = std::function<void(bool ok, const std::string& error)>;

    virtual ~Capture() = default;
    virtual void start(const CaptureTarget& target, ReadyFn ready) = 0;
    // Copies the most recent frame. Returns false if none arrived yet.
    virtual bool grab(Image& out) = 0;
    virtual void stop() = 0;
    // A new restore token handed out by the portal (empty if none).
    virtual std::string restore_token() const { return {}; }
};
