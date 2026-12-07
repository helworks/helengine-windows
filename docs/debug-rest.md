# HelEngine player debug REST

The Windows player provides a loopback-only control session for the primary window. Start one player with HELENGINE_DEBUG_REST_PORT and HELENGINE_DEBUG_REST_TOKEN in its environment. Generate a new token for each launch (for example with Python secrets.token_hex(32)). The default launch opens no listener. Every request requires the Authorization header with the value Bearer followed by a space and the token.

| Request | Result |
| --- | --- |
| GET /state | JSON with width and height in client pixels, and the last successfully presented primary frame number. |
| POST /pointer?action=down&x=120&y=80 | Sets the primary mouse button and position. Use move and up for subsequent samples. The response identifies the frame that presented after the input snapshot was consumed. Send requests sequentially. |
| GET /frame | Top-down BMP of the resolved primary framebuffer. X-HelEngine-Frame identifies its presentation. SDR exports preserve BGRA values and HDR uses the engine's existing SDR export conversion. |

The player owns the synthetic pointer after the first pointer request for the lifetime of the session. The transport runs on the render thread with nonblocking I/O. A paused render loop does not service requests. Coordinates address the main client area, with the origin at the top left. Use a single primary window for pointer tests. App-specific navigation, fixtures and assertions belong in the client.
