#pragma once

#include "render_frame.hpp"
#include "runtime_performance.hpp"
#include "recording_session.hpp"
#include "frame_capture_session.hpp"
#include "gui/ui_frame.hpp"

#include <utility>
#include <stdexcept>
#include <memory>


class GraphicsEngineBase
{
public:
	virtual ~GraphicsEngineBase() = default;

	virtual void request_shutdown() = 0;
	virtual float get_fps() const = 0;
	virtual void run() = 0;
	virtual RuntimeGraphicsInfo get_runtime_graphics_info() { return {}; }
	// Renderless backends are immediately ready. Graphics backends acknowledge
	// a completed presentation so startup can keep servicing window events.
	virtual bool has_presented_frame(uint64_t) const { return true; }
	// Publishing is the only scene-data path from the game thread.
	void publish_completed_render_frame(RenderFramePtr frame)
	{
		render_frame_mailbox.publish_completed(std::move(frame));
	}
	CompletedRenderFramesPtr load_latest_completed_render_frames() const
	{
		return render_frame_mailbox.load_latest();
	}
	RecordingSession& get_recording_session() { return recording_session; }
	const RecordingSession& get_recording_session() const { return recording_session; }
	// The only UI exchange between the UI (game) thread and the UI renderer.
	UiRendererChannel& get_ui_channel() { return ui_channel; }
	FrameCaptureSession* get_frame_capture_session() { return frame_capture.get(); }
	void set_frame_capture_session(std::shared_ptr<FrameCaptureSession> session)
	{
		frame_capture = std::move(session);
	}

private:
	RenderFrameMailbox render_frame_mailbox;
	UiRendererChannel ui_channel;
	RecordingSession recording_session;
	std::shared_ptr<FrameCaptureSession> frame_capture;
};
