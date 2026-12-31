#include "bot.hpp"

#include <ctime>

using namespace geode::prelude;

// Rendering: plays the macro one video frame at a time, draws each frame into a hidden picture
// of the right size, and hands it to ffmpeg (brain/src/video.rs).

namespace {
    bool s_active = false;
    int s_fps = 60, s_width = 0, s_height = 0;
    int s_afterEnd = 0;
    GLuint s_buffer = 0, s_picture = 0, s_depth = 0;
    std::vector<uint8_t> s_pixels;
    std::string s_output;

    constexpr int END_SECONDS = 3; // how long to keep filming after the level is done

    bool makePicture() {
        GLint oldBuffer = 0, oldTexture = 0, oldDepth = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &oldBuffer);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &oldTexture);
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &oldDepth);

        glGenTextures(1, &s_picture);
        glBindTexture(GL_TEXTURE_2D, s_picture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, s_width, s_height, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenRenderbuffers(1, &s_depth);
        glBindRenderbuffer(GL_RENDERBUFFER, s_depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, s_width, s_height);
        glGenFramebuffers(1, &s_buffer);
        glBindFramebuffer(GL_FRAMEBUFFER, s_buffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_picture, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, s_depth);
        bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

        glBindFramebuffer(GL_FRAMEBUFFER, oldBuffer);
        glBindTexture(GL_TEXTURE_2D, oldTexture);
        glBindRenderbuffer(GL_RENDERBUFFER, oldDepth);
        return ok;
    }

    void deletePicture() {
        glDeleteFramebuffers(1, &s_buffer);
        glDeleteTextures(1, &s_picture);
        glDeleteRenderbuffers(1, &s_depth);
        s_buffer = s_picture = s_depth = 0;
        s_pixels = {};
    }

    std::string safeName(std::string name) {
        for (auto& c : name) if (!isalnum(static_cast<unsigned char>(c)) && c != ' ' && c != '-') c = '_';
        return name;
    }
}

namespace render {
    bool active() { return s_active; }
    int fps() { return s_fps; }

    void start() {
        auto layer = PlayLayer::get();
        if (s_active || !layer) return;
        if (!brain_macro_inputs(g.brain)) {
            return Notification::create("Load a macro first", NotificationIcon::Error)->show();
        }
        auto mod = Mod::get();
        auto window = CCDirector::get()->getWinSize();
        s_fps = mod->getSettingValue<int64_t>("render-fps");
        s_height = mod->getSettingValue<int64_t>("render-height") / 2 * 2;
        s_width = static_cast<int>(s_height * window.width / window.height) / 2 * 2;
        s_afterEnd = 0;

        auto level = layer->m_level;
        std::string song = level->getAudioFileName();
        if (level->m_songID == 0) song = CCFileUtils::get()->fullPathForFilename(song.c_str(), false);
        if (!asp::fs::PathView(song).exists()) song.clear();

        std::string levelName = level->m_levelName;
        s_output = (
            actions::renders() / fmt::format("{} {}.mp4", safeName(levelName), std::time(nullptr))
        ).string();
        auto ffmpeg = mod->getSettingValue<std::string>("ffmpeg");
        // All three run on the graphics card (NVENC).
        auto codec = mod->getSettingValue<std::string>("render-codec");
        if (codec == "H.264" && s_width > 4096) {
            return Notification::create("H.264 can't be that big. Use HEVC or AV1", NotificationIcon::Error)->show();
        }
        auto options = fmt::format(
            "-c:v {} -preset p5 -tune hq -rc vbr -cq {} -b:v 0 {}",
            codec == "AV1" ? "av1_nvenc" : codec == "HEVC" ? "hevc_nvenc -tag:v hvc1" : "h264_nvenc",
            mod->getSettingValue<int64_t>("render-quality"),
            mod->getSettingValue<std::string>("render-extra")
        );
        VideoSettings settings {
            Text(ffmpeg), Text(s_output), Text(options), Text(song),
            layer->m_levelSettings->m_songOffset, 1.0,
            static_cast<uint32_t>(s_width), static_cast<uint32_t>(s_height), static_cast<uint32_t>(s_fps)
        };
        s_pixels.resize(static_cast<size_t>(s_width) * s_height * 3);
        if (!makePicture()) {
            deletePicture();
            return Notification::create("Your graphics card refused that size", NotificationIcon::Error)->show();
        }
        if (!brain_video_start(g.brain, &settings)) {
            deletePicture();
            return Notification::create("Couldn't start ffmpeg. Check its path in the settings", NotificationIcon::Error)->show();
        }
        g.stepper = false;
        actions::start(Play); // before turning on: a restart while rendering ends the video
        s_active = g.rendering = true;
        g.updateFps();
        g.updateAudio();
    }

    void finish() {
        if (!s_active) return;
        s_active = g.rendering = false;
        g.updateFps();
        bool ok = brain_video_finish(g.brain);
        deletePicture();
        g.updateAudio();
        Notification::create(
            ok ? "Video saved" : "ffmpeg failed. The reason is in the .log file next to the video",
            ok ? NotificationIcon::Success : NotificationIcon::Error
        )->show();
    }

    void frame(PlayLayer* layer) {
        GLint oldBuffer = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &oldBuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, s_buffer);
        glViewport(0, 0, s_width, s_height);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        layer->visit();
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, s_width, s_height, GL_RGB, GL_UNSIGNED_BYTE, s_pixels.data());
        glBindFramebuffer(GL_FRAMEBUFFER, oldBuffer);
        CCDirector::get()->setViewport();

        if (!brain_video_frame(g.brain, s_pixels.data(), s_pixels.size())) return finish();
        if ((layer->m_hasCompletedLevel || layer->m_player1->m_isDead) && ++s_afterEnd >= END_SECONDS * s_fps) {
            finish();
        }
    }
}
