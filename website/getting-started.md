# Get started

[Download the Linux SDK](downloads.html), extract it and set the pkg-config search path. The archive contains both linkage models. Choose one per executable.

```bash
archive=sulfur-{{version}}-linux-x86_64.tar.gz
sha256sum -c "$archive.sha256"
tar -xzf "$archive"
sdk="$PWD/${archive%.tar.gz}"
export PKG_CONFIG_PATH="$sdk/lib/pkgconfig"
export LD_LIBRARY_PATH="$sdk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
```

Use a C23-capable compiler. See [system dependencies](downloads.html#system-dependencies) for Vulkan, Wayland, PipeWire and scripting runtimes.

## Load a scene

Save as `inspect.c`. The generic loader identifies the format. A successful call returns an owned document. An instance or runtime created from it must be destroyed before the document.

```c
#include <inttypes.h>
#include <stdio.h>
#include <sulfur/format/scene_document.h>

int main(int argc, char **argv)
{
    if (argc != 2) {
        fputs("Usage: inspect SCENE_LOCATION\n", stderr);
        return 2;
    }

    sulfur_scene_document *document = NULL;
    sulfur_status status = sulfur_scene_load(argv[1], &document);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene_document_info info;
        status = sulfur_scene_document_get_info(document, &info);
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("Animation clips: %" PRIu32 "\n", info.animation_count);
        }
        sulfur_scene_document_destroy(document);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: %s\n", argv[1], sulfur_status_string(status));
        return 1;
    }
    return 0;
}
```

```bash
clang -std=c23 inspect.c $(pkg-config --cflags --libs sulfur-format-scene) -o inspect
./inspect model.glb
```

Add the installed X3D adapter when using X3D. For static X3D link with `sulfur-format-x3d` explicitly.

## Draw a visual resource

Link `sulfur-graphics-svg` and include `<sulfur/format.h>` and `<sulfur/graphics.h>`. Load once before the render loop, draw inside an active frame and destroy the artwork at shutdown. The same workflow works with a window, a pane or an offscreen Graphics target.

```c
sulfur_visual *artwork = NULL;
sulfur_status status = sulfur_visual_load(location, &artwork);
if (status == SULFUR_STATUS_SUCCESS) {
    status = sulfur_graphics_draw_visual(active_target, artwork, 0, 0, 320, 240);
    sulfur_visual_destroy(artwork);
}
```

The [Graphics guide](technical-reference.html#loading-and-drawing-visuals) covers memory loading and render state. The [image gallery](https://github.com/totalknowledge/sulfur/tree/main/examples/graphics) includes a windowed application with image and SVG drawing.

## Run native Math

The `sulfur-math` package requires no Vulkan setup. This dot product is a complete program.

```c
#include <stdio.h>
#include <sulfur/math/vector.h>

int main(void)
{
    const sulfur_vec3f x = {1.0f, 2.0f, 3.0f};
    const sulfur_vec3f y = {2.0f, 0.0f, 1.0f};
    printf("%g\n", (double)sulfur_vec3f_dot(x, y));
    return 0;
}
```

```bash
clang -std=c23 dot.c $(pkg-config --cflags --libs sulfur-math) -o dot
./dot
```

## Play audio

Link `sulfur-format-audio` and install the PipeWire companion for Linux playback. For a short sound, the following helper decodes up to one second, starts a stream, and queues the samples. Keep the returned stream and its Audio context alive while the sound plays. Use the stream clock or queue depth to determine when to stop the stream. Longer tracks can reuse a buffer and feed the stream as queue space becomes available.

```c
#include <sulfur/format/audio.h>

sulfur_status play_preview(sulfur_audio_context *audio, const char *location,
    sulfur_audio_stream **output)
{
    sulfur_audio_decoder *decoder = NULL;
    sulfur_audio_buffer *buffer = NULL;
    sulfur_audio_stream *stream = NULL;
    sulfur_audio_decoder_info info;
    sulfur_audio_buffer_view pcm;
    size_t count = 0;
    size_t written = 0;
    *output = NULL;

    sulfur_status status = sulfur_audio_load(location, &decoder);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_decoder_get_info(decoder, &info);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_create(&info.format, info.format.sample_rate, &buffer);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_get_view(buffer, &pcm);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_decoder_read(decoder, &pcm, &count);
    }
    if (status == SULFUR_STATUS_SUCCESS && count > 0) {
        const sulfur_audio_playback_desc desc = {
            .device = SULFUR_AUDIO_DEFAULT_DEVICE, .format = info.format, .queue_frames = count,
        };
        status = sulfur_audio_playback_create(audio, &desc, &stream);
    }
    if (status == SULFUR_STATUS_SUCCESS && stream != NULL) {
        pcm.frames = count;
        status = sulfur_audio_stream_write(stream, &pcm, &written);
        if (status == SULFUR_STATUS_SUCCESS && written == count) {
            status = sulfur_audio_stream_start(stream);
        } else if (status == SULFUR_STATUS_SUCCESS) {
            status = SULFUR_STATUS_RESOURCE_BUSY;
        }
    }

    sulfur_audio_buffer_destroy(buffer);
    sulfur_audio_decoder_destroy(decoder);
    if (status == SULFUR_STATUS_SUCCESS) {
        *output = stream;
    } else {
        sulfur_audio_stream_destroy(stream);
    }
    return status;
}
```

Create the Audio context with `sulfur_audio_context_create`. Stream creation initializes the available system backend. After playback, destroy the stream before the context. A file with no decoded samples returns success with a null stream. The [Audio file and stream recipes](technical-reference.html#audio-files) cover larger streams and offline alternatives.

## Run a trusted script

With `sulfur-embed` and the JavaScript companion discoverable, run a `.js` file with the same generic operation used for other available languages. Save as `run.c`.

```c
#include <stdio.h>
#include <sulfur/embed.h>

int main(int argc, char **argv)
{
    if (argc != 2) {
        fputs("Usage: run SCRIPT_LOCATION\n", stderr);
        return 2;
    }
    sulfur_embed_context *context = NULL;
    sulfur_embed_diagnostic diagnostic = {0};
    sulfur_status status = sulfur_embed_load(argv[1], NULL, &context, &diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: %s\n", sulfur_status_string(status), diagnostic.message);
    }
    if (context != NULL) {
        sulfur_status cleanup = sulfur_embed_context_destroy(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
```

```bash
clang -std=c23 run.c $(pkg-config --cflags --libs sulfur-embed) -o run
printf '1 + 2;\n' > example.js
./run example.js
```

For native bindings, open an empty context with `sulfur_embed_context_open` and register the bindings before execution. For untrusted code, use the [policy-controlled worker API](technical-reference.html#execution-policy-and-linux-workers).

## Choose a linkage model

The SDK publishes one pkg-config package per module. `sulfur` is an aggregate of the primary modular libraries. For the bundled library, point `PKG_CONFIG_PATH` at `$sdk/monolithic/lib/pkgconfig`, use `sulfur-monolithic` and configure the loader for `$sdk/monolithic/lib`. Choose the corresponding monolithic companion packages for scripting or PipeWire.

Use `pkg-config --static` for the full static link flags. Explicitly select archives when shared libraries are also installed, or stage a static-only SDK when building from source. [Package and linkage details](architecture.html#select-packages-for-your-application)
