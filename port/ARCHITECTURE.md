# Native port architecture

## Follow a frame

1. [main.cpp](main.cpp) starts the guest and the Windows services. The [frame clock](runtime/frame_clock.cpp) owns the presentation thread, processes FIFO work and delivers the guest flip and vblank callbacks.
2. The guest submits RSX methods through cellGcmSys. The [FIFO code](rsx/fifo/) handles command storage, display queue state and visibility reports. [NV0039 transfers](rsx/nv0039_transfer.inc) use the same ordered command stream.
3. The [D3D12 queue](renderer/queue/) submits the recorded work. Its consumer identifiers describe the operation that needs a result. A signal covers work already submitted to the queue. Consumers and buffer reuse must wait for the corresponding fence when completion is required.
4. The backend presents the selected display buffer. The frame clock records one set of [F3 metrics](runtime/overlay_window.cpp) per guest flip. Startup presentations have no guest flip.

## Find the implementation

| Area | Code |
| --- | --- |
| Vertex decoding, index expansion and upload | [renderer/vertices](renderer/vertices/) |
| Render targets, feedback, depth and stencil | [renderer/surfaces](renderer/surfaces/) |
| Texture formats, sampling and mip uploads | [renderer/textures](renderer/textures/) |
| Fragment translation and pipeline caching | [Fragment preparation](../scripts/prepare_fragment_shader.py), [shader programs and caches](renderer/shaders/), [HLSL](shaders/) |
| GPU timings and PIX capture | [renderer/queue](renderer/queue/), [renderer/diagnostics](renderer/diagnostics/) |
| Framebuffer image and diagnostic panel | [Capture writer](diagnostics/frame_capture.cpp), [shared F3 painter](diagnostics/overlay/overlay_painter.cpp) |
| Native compatibility and focused checks | [compat](compat/), [check registry](checks/registry.cpp), [Python tests](../tests/) |

## How the pieces are built

[CMakeLists.txt](CMakeLists.txt) defines the Windows executable and its dependencies.
[PortPreparation.cmake](cmake/PortPreparation.cmake) finds the SDK and guest lift and invokes [prepare_runtime.py](../scripts/prepare_runtime.py).
The [GCM](../scripts/prepare_gcm.py) and [renderer](../scripts/prepare_renderer.py) generators compose the checked-in implementations with the pinned SDK into build-local translation units. Extend the generator or the owning module, then inspect the generated unit and run its registered check.

## Capture a frame with F3

Pass `-CaptureOverlay` to [run-game.ps1](../scripts/run-game.ps1) to save the backbuffer with the F3 panel. The renderer reads the pixels after GPU completion. On the same thread, the frame clock records the flip, paints the panel with that flip's measurements and publishes the finished BMP. The run log records the filename, flip number, timing and dimensions. Capturing introduces readback and disk I/O into the measured session.
