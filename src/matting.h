#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Runs Longpipe's matting model on a background thread.
// The render thread hands in small BGRA frames and picks up the newest mask.
class Matting {
public:
	enum class Quality { Auto = 0, Best, Balanced, Fast };

	Matting();
	~Matting();

	void configure(Quality quality, bool use_gpu);
	void set_smoothing(float smoothness) { smoothness_.store(smoothness); }

	// Size the render thread should scale frames to (0 until a model is loaded).
	void input_size(uint32_t &w, uint32_t &h) const;
	// Copies one BGRA frame. Ignored if its size isn't the current input size.
	void submit(const uint8_t *bgra, uint32_t linesize, uint32_t w, uint32_t h, uint64_t frame_id);
	// Copies the newest mask (one byte per pixel) if it is newer than `version`.
	bool fetch_mask(std::vector<uint8_t> &out, uint32_t &w, uint32_t &h, uint64_t &version, uint64_t &frame_id);

	std::string status() const;

private:
	struct Step {
		const char *tier;
		uint32_t w, h;
		bool gpu;
	};

	void run();
	bool load(const Step &step);
	void infer(const std::vector<uint8_t> &frame);
	std::vector<Step> ladder() const;

	std::thread thread_;
	mutable std::mutex mutex_;
	std::condition_variable cv_;
	bool stop_ = false;
	bool reconfigure_ = true;
	bool restart_ladder_ = true; // user changed settings: start from the top again

	Quality quality_ = Quality::Auto;
	bool use_gpu_ = true;
	std::atomic<float> smoothness_{0.5f};

	// Frame hand-off (guarded by mutex_).
	std::vector<uint8_t> pending_;
	bool has_pending_ = false;
	uint64_t pending_id_ = 0;
	std::atomic<uint32_t> in_w_{0}, in_h_{0};

	// Mask output (guarded by mutex_).
	std::vector<uint8_t> mask_;
	uint32_t mask_w_ = 0, mask_h_ = 0;
	uint64_t mask_version_ = 0;
	uint64_t mask_frame_ = 0;
	uint64_t frame_id_ = 0; // worker: id of the frame being processed

	std::string status_;

	// Worker-thread state.
	struct Session;
	std::unique_ptr<Session> session_;
	std::vector<float> input_, state_, prev_rgb_;
	std::vector<uint8_t> out_;
	size_t step_index_ = 0;
	double time_sum_ = 0;
	int time_count_ = 0;
};
