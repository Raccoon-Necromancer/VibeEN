#include <rccfrg/anim/clip_player.hpp>

namespace rccfrg::anim {

void ClipPlayer::play(const data::ClipDef* clip, bool restart) {
    if (clip == m_clip && !restart) {
        return;
    }
    m_clip = clip;
    m_step = 1;
    m_time = 0;
    m_finished = false;
    m_event = nullptr;
    m_position = 0;
    if (m_clip != nullptr) {
        enterPosition(0);
    }
}

void ClipPlayer::advance(int speedPercent) {
    m_event = nullptr;
    if (m_clip == nullptr || m_finished || speedPercent <= 0) {
        return;
    }
    const auto count = static_cast<int>(m_clip->frames.size());
    const std::int64_t frameLength = static_cast<std::int64_t>(m_clip->frameTime) * 100;
    m_time += speedPercent;
    while (m_time >= frameLength && !m_finished) {
        m_time -= frameLength;
        if (count == 1) {
            if (m_clip->loop == data::LoopMode::Once) {
                m_finished = true;
            }
            continue;
        }
        int next = m_position + m_step;
        switch (m_clip->loop) {
        case data::LoopMode::Once:
            if (next >= count) {
                m_finished = true;
                continue;
            }
            break;
        case data::LoopMode::Loop:
            next %= count;
            break;
        case data::LoopMode::PingPong:
            if (next >= count || next < 0) {
                m_step = -m_step;
                next = m_position + m_step;
            }
            break;
        }
        enterPosition(next);
    }
}

int ClipPlayer::frame() const noexcept {
    if (m_clip == nullptr || m_clip->frames.empty()) {
        return 0;
    }
    return m_clip->frames[static_cast<std::size_t>(m_position)];
}

void ClipPlayer::enterPosition(int position) {
    m_position = position;
    const auto it = m_clip->events.find(position);
    if (it != m_clip->events.end()) {
        m_event = &it->second;
    }
}

} // namespace rccfrg::anim
