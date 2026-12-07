#pragma once

#include "WallpaperEngine/Input/MouseInput.h"

#include <array>
#include <cstdint>
#include <sys/socket.h>

namespace WallpaperEngine::Input::Drivers {
/**
 * Off-screen input starts at the center. A duplex frame stream can send five-byte samples:
 * X and Y as big-endian uint16 fractions (Y down), then left, right and presence bits.
 */
class HeadlessMouseInput final : public MouseInput {
public:
    void attach (int fd, glm::ivec2 size) {
	int type = 0;
	socklen_t length = sizeof (type);
	if (getsockopt (fd, SOL_SOCKET, SO_TYPE, &type, &length) == 0 && type == SOCK_STREAM) {
	    this->m_fd = fd;
	    this->m_size = size;
	}
    }

    void update () override { }

    void readFrame () {
	if (this->m_fd < 0) {
	    return;
	}
	for (int i = 0; i < 32; ++i) {
	    const auto count = recv (
		this->m_fd, this->m_sample.data () + this->m_filled, this->m_sample.size () - this->m_filled,
		MSG_DONTWAIT
	    );
	    if (count <= 0) {
		return;
	    }
	    this->m_filled += count;
	    if (this->m_filled < this->m_sample.size ()) {
		continue;
	    }
	    this->m_filled = 0;
	    this->m_position = {
		(this->m_sample[0] * 256 + this->m_sample[1]) / 65535.0,
		(this->m_sample[2] * 256 + this->m_sample[3]) / 65535.0,
	    };
	    const auto previous = this->m_buttons;
	    this->m_buttons = this->m_sample[4];
	    // A press and release between frames must still reach the scene on separate frames.
	    if ((previous & 3) != (this->m_buttons & 3)) {
		return;
	    }
	}
    }

    [[nodiscard]] glm::dvec2 position () const override {
	return { this->m_position.x * this->m_size.x, (1.0 - this->m_position.y) * this->m_size.y };
    }
    [[nodiscard]] glm::dvec2 normalized () const override { return this->m_position; }
    [[nodiscard]] bool hasPointer () const override { return (this->m_buttons & 4) != 0; }
    [[nodiscard]] MouseClickStatus leftClick () const override { return (this->m_buttons & 1) ? Clicked : Released; }
    [[nodiscard]] MouseClickStatus rightClick () const override { return (this->m_buttons & 2) ? Clicked : Released; }

private:
    int m_fd = -1;
    glm::ivec2 m_size { 0, 0 };
    glm::dvec2 m_position { 0.5, 0.5 };
    std::array<uint8_t, 5> m_sample {};
    size_t m_filled = 0;
    uint8_t m_buttons = 0;
};
} // namespace WallpaperEngine::Input::Drivers
