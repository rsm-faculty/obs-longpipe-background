/*
obs-longpipe-background
Copyright (C) 2026 RSM Smart Music & Dance Academy

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "matting.h"
#include "ort-loader.h"

#include <onnxruntime_cxx_api.h>
#ifdef _WIN32
#include <dml_provider_factory.h>
#endif

#include <obs-module.h>
#include <util/platform.h>
#include <plugin-support.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace {

// Longpipe landscape canvases (width x height), from the model manifest.
struct Tier {
	const char *name;
	uint32_t w, h;
};
constexpr Tier kLarge{"large", 640, 400};
constexpr Tier kMedium{"medium", 512, 320};
constexpr Tier kSmall{"small", 384, 224};

// A frame slower than this means we can't keep up with a 30 fps camera.
constexpr double kBudgetMs = 28.0;
constexpr int kTimingFrames = 45;

bool read_file(const char *path, std::vector<char> &out)
{
	FILE *f = os_fopen(path, "rb");
	if (!f)
		return false;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (size <= 0) {
		fclose(f);
		return false;
	}
	out.resize((size_t)size);
	size_t got = fread(out.data(), 1, out.size(), f);
	fclose(f);
	return got == out.size();
}

} // namespace

struct Matting::Session {
	Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "obs-longpipe-background"};
	Ort::Session session{nullptr};
	Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
	std::string input_name, output_name;
	uint32_t w = 0, h = 0;
	bool gpu = false;
};

Matting::Matting()
{
	thread_ = std::thread([this] { run(); });
}

Matting::~Matting()
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		stop_ = true;
	}
	cv_.notify_all();
	if (thread_.joinable())
		thread_.join();
}

void Matting::configure(Quality quality, bool use_gpu)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (quality == quality_ && use_gpu == use_gpu_ && !reconfigure_)
			return;
		quality_ = quality;
		use_gpu_ = use_gpu;
		reconfigure_ = true;
		restart_ladder_ = true;
	}
	cv_.notify_all();
}

void Matting::input_size(uint32_t &w, uint32_t &h) const
{
	w = in_w_.load();
	h = in_h_.load();
}

void Matting::submit(const uint8_t *bgra, uint32_t linesize, uint32_t w, uint32_t h, uint64_t frame_id)
{
	if (w == 0 || w != in_w_.load() || h != in_h_.load())
		return;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		pending_.resize((size_t)w * h * 4);
		for (uint32_t y = 0; y < h; y++)
			memcpy(pending_.data() + (size_t)y * w * 4, bgra + (size_t)y * linesize, (size_t)w * 4);
		has_pending_ = true;
		pending_id_ = frame_id;
	}
	cv_.notify_all();
}

bool Matting::fetch_mask(std::vector<uint8_t> &out, uint32_t &w, uint32_t &h, uint64_t &version, uint64_t &frame_id)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (mask_version_ == version || mask_.empty())
		return false;
	out = mask_;
	w = mask_w_;
	h = mask_h_;
	version = mask_version_;
	frame_id = mask_frame_;
	return true;
}

std::string Matting::status() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return status_;
}

std::vector<Matting::Step> Matting::ladder() const
{
	// Called with mutex_ held. Order = what we try first; we step down when too slow.
	bool gpu = use_gpu_ && ort_has_directml();
	std::vector<Step> steps;
	auto add = [&](const Tier &t, bool g) {
		if (!g || gpu)
			steps.push_back({t.name, t.w, t.h, g});
	};
	switch (quality_) {
	case Quality::Best:
		add(kLarge, true);
		add(kLarge, false);
		break;
	case Quality::Balanced:
		add(kMedium, true);
		add(kMedium, false);
		break;
	case Quality::Fast:
		add(kSmall, true);
		add(kSmall, false);
		break;
	case Quality::Auto:
	default:
		add(kLarge, true);
		add(kMedium, true);
		add(kLarge, false);
		add(kMedium, false);
		add(kSmall, false);
		break;
	}
	return steps;
}

bool Matting::load(const Step &step)
{
	char *path = obs_module_file((std::string("models/") + step.tier + ".onnx").c_str());
	std::vector<char> model;
	bool ok = path && read_file(path, model);
	bfree(path);
	if (!ok) {
		obs_log(LOG_ERROR, "model file models/%s.onnx is missing", step.tier);
		return false;
	}

	try {
		auto s = std::make_unique<Session>();
		Ort::SessionOptions opts;
		opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
		if (step.gpu) {
#ifdef _WIN32
			opts.DisableMemPattern();
			opts.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
			const OrtDmlApi *dml = nullptr;
			Ort::ThrowOnError(Ort::GetApi().GetExecutionProviderApi("DML", ORT_API_VERSION,
										reinterpret_cast<const void **>(&dml)));
			OrtDmlDeviceOptions dev{HighPerformance, Gpu};
			Ort::ThrowOnError(dml->SessionOptionsAppendExecutionProvider_DML2(opts, &dev));
#else
			return false;
#endif
		} else {
			unsigned cores = std::max(1u, std::thread::hardware_concurrency());
			// Leave room for OBS's own encoding work.
			opts.SetIntraOpNumThreads((int)std::clamp(cores / 2, 1u, 4u));
			opts.SetInterOpNumThreads(1);
		}
		s->session = Ort::Session(s->env, model.data(), model.size(), opts);
		Ort::AllocatorWithDefaultOptions alloc;
		s->input_name = s->session.GetInputNameAllocated(0, alloc).get();
		s->output_name = s->session.GetOutputNameAllocated(0, alloc).get();
		s->w = step.w;
		s->h = step.h;
		s->gpu = step.gpu;
		session_ = std::move(s);
	} catch (const std::exception &e) {
		obs_log(LOG_WARNING, "could not start %s model on %s: %s", step.tier,
			step.gpu ? "graphics chip" : "CPU", e.what());
		return false;
	}

	size_t n = (size_t)step.w * step.h;
	input_.assign(n * 3, 0.0f);
	state_.clear();
	prev_rgb_.assign(n * 3, 0.0f);
	out_.assign(n, 0);
	time_sum_ = 0;
	time_count_ = 0;
	in_w_.store(step.w);
	in_h_.store(step.h);
	obs_log(LOG_INFO, "running %s model (%ux%u) on %s", step.tier, step.w, step.h,
		step.gpu ? "graphics chip" : "CPU");
	return true;
}

void Matting::infer(const std::vector<uint8_t> &frame)
{
	const uint32_t w = session_->w, h = session_->h;
	const size_t n = (size_t)w * h;

	// BGRA bytes -> planar RGB floats 0..1 (the model wants no other normalisation).
	float *r = input_.data(), *g = r + n, *b = g + n;
	for (size_t i = 0; i < n; i++) {
		const uint8_t *p = frame.data() + i * 4;
		b[i] = p[0] * (1.0f / 255.0f);
		g[i] = p[1] * (1.0f / 255.0f);
		r[i] = p[2] * (1.0f / 255.0f);
	}

	const int64_t in_shape[4] = {1, 3, (int64_t)h, (int64_t)w};
	Ort::Value in = Ort::Value::CreateTensor<float>(session_->mem, input_.data(), input_.size(), in_shape, 4);
	const char *in_names[] = {session_->input_name.c_str()};
	const char *out_names[] = {session_->output_name.c_str()};

	auto t0 = std::chrono::steady_clock::now();
	auto outs = session_->session.Run(Ort::RunOptions{nullptr}, in_names, &in, 1, out_names, 1);
	double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	const float *alpha = outs[0].GetTensorData<float>();

	// Temporal smoothing: still areas blend with the previous mask (no flicker),
	// moving areas follow the new mask straight away (no ghosting).
	const float smooth = std::clamp(smoothness_.load(), 0.0f, 1.0f);
	const float base = 1.0f - 0.85f * smooth;
	bool first = state_.empty();
	if (first)
		state_.assign(n, 0.0f);
	for (size_t i = 0; i < n; i++) {
		float a = std::clamp(alpha[i], 0.0f, 1.0f);
		if (first) {
			state_[i] = a;
		} else {
			float motion = (std::fabs(r[i] - prev_rgb_[i]) + std::fabs(g[i] - prev_rgb_[n + i]) +
					std::fabs(b[i] - prev_rgb_[2 * n + i])) *
				       (1.0f / 3.0f);
			// A big jump in the mask itself also means movement (e.g. an arm moving over a similar colour).
			float k =
				base + (1.0f - base) * std::min(1.0f, motion * 30.0f + std::fabs(a - state_[i]) * 3.0f);
			state_[i] += k * (a - state_[i]);
		}
		out_[i] = (uint8_t)std::lround(state_[i] * 255.0f);
	}
	memcpy(prev_rgb_.data(), input_.data(), n * 3 * sizeof(float));

	{
		std::lock_guard<std::mutex> lock(mutex_);
		mask_ = out_;
		mask_w_ = w;
		mask_h_ = h;
		mask_version_++;
		mask_frame_ = frame_id_;
	}

	// Skip the first frames (warm-up), then judge speed.
	static thread_local int warmup = 0;
	if (warmup < 5) {
		warmup++;
		return;
	}
	time_sum_ += ms;
	if (++time_count_ >= kTimingFrames) {
		double avg = time_sum_ / time_count_;
		time_sum_ = 0;
		time_count_ = 0;
		std::lock_guard<std::mutex> lock(mutex_);
		char buf[160];
		snprintf(buf, sizeof(buf), "%s model on %s, %.0f ms per frame",
			 session_->w == kLarge.w    ? "Best"
			 : session_->w == kMedium.w ? "Balanced"
						    : "Fast",
			 session_->gpu ? "graphics chip" : "processor", avg);
		status_ = buf;
		if (avg > kBudgetMs && step_index_ + 1 < ladder().size()) {
			obs_log(LOG_INFO, "%.1f ms per frame is too slow, trying a lighter setting", avg);
			step_index_++;
			reconfigure_ = true;
			warmup = 0;
		}
	}
}

void Matting::run()
{
	std::string err;
	if (!ort_load(err)) {
		std::lock_guard<std::mutex> lock(mutex_);
		status_ = "Not working: " + err;
		return;
	}

	std::vector<uint8_t> frame;
	for (;;) {
		std::vector<Step> steps;
		{
			std::unique_lock<std::mutex> lock(mutex_);
			cv_.wait(lock, [this] { return stop_ || reconfigure_ || has_pending_; });
			if (stop_)
				break;
			if (reconfigure_) {
				steps = ladder();
				if (restart_ladder_)
					step_index_ = 0;
				restart_ladder_ = false;
				reconfigure_ = false;
				has_pending_ = false;
			} else {
				frame.swap(pending_);
				frame_id_ = pending_id_;
				has_pending_ = false;
			}
		}

		if (!steps.empty()) {
			// (Re)load: try from the current step downwards until one starts.
			session_.reset();
			in_w_.store(0);
			in_h_.store(0);
			bool loaded = false;
			while (step_index_ < steps.size() && !(loaded = load(steps[step_index_])))
				step_index_++;
			std::lock_guard<std::mutex> lock(mutex_);
			status_ = loaded ? "Starting…" : "Not working: no model could start";
			continue;
		}
		if (!session_ || frame.size() != (size_t)session_->w * session_->h * 4)
			continue;
		try {
			infer(frame);
		} catch (const std::exception &e) {
			obs_log(LOG_ERROR, "matting failed: %s", e.what());
			std::lock_guard<std::mutex> lock(mutex_);
			status_ = std::string("Not working: ") + e.what();
			session_.reset();
			in_w_.store(0);
		}
	}
	session_.reset();
}
