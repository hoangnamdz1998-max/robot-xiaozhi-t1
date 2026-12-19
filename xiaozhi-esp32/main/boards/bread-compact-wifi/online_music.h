#ifndef ONLINE_MUSIC_H
#define ONLINE_MUSIC_H

#include <string>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

class OnlineMusic {
public:
    static OnlineMusic& GetInstance();

    void Play(const std::string& song_name, const std::string& artist = "", const std::string& source = "zing", bool force_random = false);
    void Stop();
    void StopAndResumeChat();
    bool IsPlaying() const { return is_playing_.load(); }
    const std::string& GetCurrentSong() const { return current_song_; }
    const std::string& GetCurrentArtist() const { return current_artist_; }

private:
    OnlineMusic();
    ~OnlineMusic();

    static void MusicTask(void* param);
    bool RunMusicTask();

    std::atomic<bool> is_playing_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> resume_chat_on_stop_{false};
    TaskHandle_t task_handle_ = nullptr;
    std::string current_song_;
    std::string current_artist_;
    std::string current_source_;
    std::string random_query_;
    bool is_random_pick_ = false;
};

#endif // ONLINE_MUSIC_H
