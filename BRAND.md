# FrameDAG Brand Guide — Media Server

<p align="center">
  <img src="brand/framedag-mark.svg" alt="FrameDAG mark" width="88" height="88" />
</p>

## Identity

| Item | Value |
| --- | --- |
| Product name | **FrameDAG** |
| Positioning | **C++20 WebRTC & Media Server** |
| Website | [framedag.com](https://framedag.com) |
| Repository | [`framedag`](https://github.com/framedag/framedag) |
| Companion platform | [`framedag-platform`](https://github.com/framedag/framedag-platform) |
| Management UI | **FrameDAG Management Console** |

FrameDAG is written as one word with a capital `F` and `DAG`: `FrameDAG`.
The project was formerly branded as OWT-Server / Open WebRTC Toolkit (OWT);
the FrameDAG rebrand is a clean break across brand and technical identifiers.

## Brand assets

- Primary mark: [`brand/framedag-mark.svg`](brand/framedag-mark.svg)
- Management Console favicon: [`framedag-edge/management_console/public/favicon.svg`](../framedag-edge/management_console/public/favicon.svg)
- Shared palette (see also `framedag-platform/BRAND.md`):
  - Frame Ink `#18181B`
  - Frame Signal `#10B981`
  - Frame Mint `#34D399`
  - Frame Mist `#A7F3D0`
  - Frame Paper `#FAFAFA`

## Technical identifiers

| Surface | FrameDAG value |
| --- | --- |
| CMake project | `framedag` |
| Service binaries | `framedag_cluster_manager`, `framedag_webrtc_agent`, `framedag_audio_agent`, `framedag_video_agent`, `framedag_media_hub`, `framedag_recording_agent`, `framedag_streaming_agent`, `framedag_sip_gateway` (MediaHub core); `framedag_management_api`, `framedag_portal` are provided by the separate `framedag-edge` repository |
| ABI-isolated adapter | `libframedag_rtc_adapter.so` |
| CMake options | `FRAMEDAG_BUILD_TESTS`, `FRAMEDAG_ENABLE_SANITIZERS`, `FRAMEDAG_WEBRTC_DIR` |
| C++ namespaces | `framedag`, `framedag_base`, `framedag_auth`, `framedag_mgmt`, `framedag_portal`, `framedag_webrtc`, `framedag_audio`, `framedag_video`, `framedag_media_hub`, `framedag_cluster`, `framedag_sip`, `framedag_streaming`, `framedag_recording`, `framedag_net`, `framedag_common` |
| Protobuf packages | `framedag`, `framedag.internal`, `framedag.cluster_manager`, `framedag.media_hub`, `framedag.audio_agent`, `framedag.video_agent`, `framedag.webrtc_agent`, `framedag.recording_agent`, `framedag.streaming_agent`, `framedag.sip_gateway`, `framedag.node_manager` |
| Environment variables | `FRAMEDAG_*` (e.g. `FRAMEDAG_INTERNAL_TOKEN`, `FRAMEDAG_ADMIN_PASSWORD`, `FRAMEDAG_TLS_CERT`) |
| API key prefix | `framedag_sk_` |
| Refresh cookie | `framedag_refresh` |
| Default management DB | `framedag_management.db` |
| JWT issuer / audience | `framedag-management-api` |
| MediaSession JWT claim | `framedag: { host, secure }` |
| JWT `kid` prefix | `framedag-` |
| Management Console proxy prefixes | `/framedag-api`, `/framedag-portal` |
| Prometheus metric prefix | `framedag_` |
| Start script | `scripts/start_framedag.sh` |
| systemd unit | `deploy/systemd/framedag.service` |
| Container paths | `/opt/framedag/{bin,lib}` |

## Voice

- Direct, technical, and concrete.
- Keep protocol and standards names (WebRTC, WHIP/WHEP, SIP, GB/T 28181, OIDC, JWT, Prometheus) unchanged.
- Third-party names (Shiguredo WebRTC, FFmpeg, libnice, OpenSSL, etc.) remain intact.
