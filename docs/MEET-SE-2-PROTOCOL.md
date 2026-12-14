# OBSBOT Meet SE 2 USB protocol and Linux porting notes

The observations here apply to the OBSBOT Meet SE 2 with USB ID `3564:ff09`. The initial captures used USB descriptor `bcdDevice=0x0510`, and the gesture captures used `bcdDevice=0x0516`. The Linux checks used kernel 7.2.15. The USB device revision and the firmware version shown by OBSBOT Center are separate fields. Record both when comparing cameras. Related OBSBOT models can share an extension-unit GUID while using different commands or status layouts. [Bundled SDK analysis](SDK.md)

## USB interfaces and advertised modes

| USB interface | Role | Endpoint |
|---|---|---|
| 0 | UVC 1.00 VideoControl, including the vendor Extension Unit | `0x86` interrupt IN, 16-byte maximum packet |
| 1, alternate setting 0 | UVC VideoStreaming | `0x82` bulk IN, 512-byte maximum USB packet |
| 2 | USB AudioControl | Control transfers on endpoint zero |
| 3, alternate setting 1 | USB microphone stream | `0x85` isochronous IN, 200-byte maximum packet |

The USB configuration descriptor and Linux V4L2 enumeration showed the following maximum advertised rates. Format and frame indexes come from the descriptors, independent of their display order.

| Format index | Frame index | Format and resolution | Advertised maximum |
|---|---|---|---|
| 1 | 1 | MJPEG 1920 × 1080 | 60 fps |
| 1 | 2 | MJPEG 1280 × 720 | 60 fps |
| 1 | 3 | MJPEG 2560 × 1440 | 30 fps |
| 2 | 1 | YUYV 640 × 360 | 30 fps |
| 2 | 2 | YUYV 640 × 480 | 30 fps |

## Verified 1080p at 100 fps

The VideoStreaming probe reported a minimum frame interval of `100000` in UVC's 100 ns units, equivalent to 10 ms per frame. The firmware accepted that interval for format 1, frame 1 through the standard UVC probe and commit sequence. An independent Linux capture received 357 JPEG frames with verified 1920 × 1080 dimensions at 100.00 fps, with zero USB payload errors. The GUI subsequently rendered the mode, reopened a saved selection, and returned to standard V4L2 capture when switched back. [Linux implementation](../src/gui/MeetSe2Preview.cpp)

| Order | UVC request | `bmRequestType` | `bRequest` | `wValue` | `wIndex` | `wLength` |
|---|---|---|---|---|---|---|
| 1 | `GET_MIN(VS_PROBE_CONTROL)` | `0xa1` | `0x82` | `0x0100` | `0x0001` | 26 |
| 2 | `SET_CUR(VS_PROBE_CONTROL)` | `0x21` | `0x01` | `0x0100` | `0x0001` | 26 |
| 3 | `GET_CUR(VS_PROBE_CONTROL)` | `0xa1` | `0x81` | `0x0100` | `0x0001` | 26 |
| 4 | `SET_CUR(VS_COMMIT_CONTROL)` | `0x21` | `0x01` | `0x0200` | `0x0001` | 26 |

The host uses the `GET_MIN` block for step 2 after checking its format, frame and interval, and sets bit 0 of `bmHint` to request a fixed interval. It verifies the same fields in step 3 and sends that returned block unchanged for step 4.

| Byte offset | Type | Field | Value used or observed |
|---|---|---|---|
| 0 | LE16 | `bmHint` | Bit 0 set for the probe request |
| 2 | U8 | `bFormatIndex` | 1, MJPEG |
| 3 | U8 | `bFrameIndex` | 1, 1920 × 1080 |
| 4 | LE32 | `dwFrameInterval` | `100000` decimal, wire bytes `a0 86 01 00` |
| 18 | LE32 | `dwMaxVideoFrameSize` | Device-returned value |
| 22 | LE32 | `dwMaxPayloadTransferSize` | 32768 bytes on the tested unit. Use the negotiated value. |

Read bulk payloads from `0x82`. The first byte gives the UVC header length. The second byte uses bit 0 for frame ID, bit 1 for end of frame and bit 6 for payload error. Start a new JPEG on a frame-ID change, drop an erroneous or incomplete frame, and check the decoded resolution.

The GUI claims only interface 1 via Linux usbfs after stopping the standard preview and checking for an active V4L2 stream. Release that interface when stopping. Sending a new probe while the bulk stream was active timed out in an early test. Linux then successfully resumed standard capture after interface release. A V4L2 brightness read also succeeded while the direct stream was active. The app can feed its existing preview effects and virtual camera pipeline, and the optional native OBS source uses the same USB reader. The tested physical V4L2 device still exposes at most 60 fps at 1080p. [USB access and preview steps](../README.md#camera-preview)

### Additional MJPEG frame intervals

Start with the same 26-byte `GET_MIN` block and fixed-interval hint. Select MJPEG format 1 in byte 2, put the requested frame index in byte 3 and write the interval as LE32 at offset 4. Read back the probe and commit only a matching format, frame index and interval. The following results came from timing frame-end packets and checking the JPEG dimensions on the physical camera.

| Requested mode | Frame index | Requested interval (100 ns) | Negotiated interval | Measured result |
|---|---|---|---|---|
| 1280 × 720 at 120 fps | 2 | 83333 | 83333 | 419 frames at 121.07 fps over 3.45 s |
| 1280 × 720 at 150 fps | 2 | 66667 | 66666 | 893 frames at 149.79 fps over 5.96 s |
| 2560 × 1440 at 60 fps | 3 | 166667 | 333333 | Camera selected 30 fps |
| 1920 × 1080 at 100 fps | 1 | 100000 | 100000 | 458 frames at 99.98 fps over 4.57 s |

The USB capture reported zero payload errors in the three measured streams. Standard V4L2 capture resumed at 1080p60. The GUI requests the exact returned interval (66666 for 150 fps). Each fast mode delivered a decoded preview and a snapshot, switched back to the standard preview and reopened from its saved format ID.

To repeat the decoded-frame check, close any preview using the camera and substitute its Linux video node below. The check measures five seconds per mode after a one-second warmup and discards the images.

```bash
cmake --build build --target meet-se2-capture-check
./bin/meet-se2-capture-check /dev/video0
```

| Mode | Decoded frames | Average fps | Arrival gaps above 1.5 frame periods |
|---|---:|---:|---:|
| 1080p100 | 502 | 99.95 | 0 |
| 720p120 | 601 | 119.98 | 29 |
| 720p150 | 752 | 150.00 | 45 |

These gaps include host decoding and scheduling time. They measure uneven delivery and do not identify lost camera frames. After releasing USB, a separate 90-frame V4L2 check delivered 1080p60 and reported one dropped buffer. The camera was returned to 1080p30.

### Linux OBS receiver measurements

The optional native OBS source uses the same direct USB reader. An isolated libobs session counted incoming decoded frames with an OBS video filter. The project frame rate matched the selected camera mode. Every counted frame had the expected dimensions and an increasing timestamp.

| Camera mode | Frames received | FPS by source timestamp | FPS by arrival time |
|---|---:|---:|---:|
| 1080p100 | 1119 | 99.60 | 99.55 |
| 720p120 | 1348 | 119.46 | 119.29 |
| 720p150 | 1819 | 146.93 | 146.77 |

Releasing each source restored standard 1080p60 V4L2 capture. With the OBS project set to 100 fps, its filter received about 100 fps even with a 720p120 or 720p150 camera source. These figures measure the source in OBS. The generic virtual-camera output uses a different path. A simulated output device verified YUYV byte order, odd-width padding, negotiated format checks, rate changes and bounded queuing. The running kernel lacked the v4l2loopback module for a live loopback test.

The direct OBS source retries while visible and keeps the selected physical USB port. An isolated libobs test held the V4L2 capture interface open and released it after the OBS source started. OBS received video about 3.8 seconds after release. Toggling the microphone in both directions also triggered two real USB restarts. The same OBS source resumed 1080p100 about 1.7 and 2.3 seconds after Linux saw the camera return. Frame timestamps stayed increasing, and the original microphone setting was restored. Hiding the source stopped retries and returned the interface to V4L2. A separate test destroyed a source while its selected port was missing and confirmed that it left the available camera free.

## Vendor Extension Unit

The VideoControl interface exposes Extension Unit 2 with GUID `9a1e7291-6843-4683-6d92-39bc7906ee49`. Its descriptor advertises selectors `0x01` through `0x07` with the control bitmap `7f 00`. Read-only Linux `UVCIOC_CTRL_QUERY` tests returned `GET_LEN=60` and `GET_INFO=0x03` for all seven selectors, indicating advertised GET and SET support. The corresponding raw USB requests address `wIndex=0x0200` and `wValue=selector << 8`. Use `UVCIOC_CTRL_QUERY` on the V4L2 capture node for future vendor control tests so the video streaming interface can stay with the Linux driver. [Linux UVC Extension Unit API](https://docs.kernel.org/userspace-api/media/drivers/uvcvideo.html)

| Selector | Observed traffic or queries | Status |
|---|---|---|
| `0x02` | Framed 60-byte writes, plus reads | Header layout and CRC verified against 100 outbound captures. Also used for manual sleep/wake and the 32-bit Auto Sleep getter and setter. |
| `0x06` | 60-byte status reads and unframed 60-byte writes | Used for HDR, AI auto-framing, auto-sleep timing and microphone controls. The bundled SDK maps `12 01 value` to `cameraSetDisableSleepWithoutStreamU`. See the timing test below for observed firmware behavior. |
| `0x01`, `0x03`–`0x05`, `0x07` | Linux length and capability queries | No Meet SE 2 feature mapping verified. |

The initial 100 framed writes on selector `0x02` had the following header. This table describes the header-only form.

| Byte offset | Field | Value or encoding |
|---|---|---|
| 0 | Magic | `0xaa` |
| 1 | Flags | `0x01` in these writes |
| 2–3 | Sequence field | Little endian |
| 4–5 | Logical header length | `0x000c` little endian |
| 6–7 | Header checksum | CRC-16/USB, stored little endian |
| 8–11 | Command bytes | `0a 02 02 ab`, `0a 02 42 29`, `0a 02 82 3e` and `0a 02 c2 dc` observed |
| 12–59 | Bytes beyond the declared header | Varied between repeated requests. No meaning established. |

Calculate the header CRC over bytes 0–11 with offsets 6–7 zeroed. CRC-16/USB uses reflected polynomial `0xa001`, initial value `0xffff` and final XOR `0xffff`. For example, the observed header `aa 01 39 00 0c 00 36 9a 0a 02 02 ab` has CRC `0x9a36`. The checksum match validates framing. Attribute a new command with a controlled state change and readback before adding it to the GUI. [Related-model protocol reference](https://github.com/ananthb/libobsbot)

### Sleep and wake

OBSBOT Center on firmware `v1.3.10.1` sent manual sleep and wake through Extension Unit 2, selector 2, with the 60-byte `SET_CUR` setup packet `21 01 00 02 00 02 3c 00`.

| Offset | Encoding |
|---|---|
| 0–5 | `aa 25`, sequence number (LE16), header length `0c 00` |
| 6–7 | CRC-16/USB over bytes 0–11 with the CRC field zeroed, stored LE16 |
| 8–11 | `0a 02 c2 a0` for both actions |
| 12–13 | Argument length `04 00` |
| 14–15 | CRC-16/USB over bytes 12–19 with the CRC field zeroed, stored LE16 |
| 16–19 | LE32 value `1` for Sleep, `0` for Wake |
| 20–59 | Zero padding worked in Linux replay |

The argument block is `04 00 bf fb 01 00 00 00` for Sleep and `04 00 be 07 00 00 00 00` for Wake. Selector 6 status byte `0x09` reports `01` when awake and `03` when asleep. The USB address stayed the same and status remained readable in both states. Linux replay during 1080p30 capture measured 60 distinct downsampled images across two seconds while awake, one repeated image across two seconds while asleep, and 60 distinct images again after wake. The camera continued streaming the replacement image while asleep. Sleep and wake also succeeded during direct 1080p100 capture without releasing the USB stream.

### Auto Sleep timer

Send the same 60-byte selector 6 `SET_CUR` used by HDR with opcode `0x0b`, argument length `0x02`, and signed LE16 seconds. Zero-fill bytes 4–59. Selector 6 status bytes `0x0a`–`0x0b` report the signed value. OBSBOT Center negated the selected timeout to disable its timer and restored the positive value to re-enable it.

| Setting | Prefix | Status bytes |
|---|---|---|
| 15 seconds | `0b 02 0f 00` | `0f 00` |
| 30 seconds | `0b 02 1e 00` | `1e 00` |
| 45 seconds | `0b 02 2d 00` | `2d 00` |
| 1 minute | `0b 02 3c 00` | `3c 00` |
| 2 minutes | `0b 02 78 00` | `78 00` |
| 10 minutes | `0b 02 58 02` | `58 02` |
| Disable the 2-minute timer | `0b 02 88 ff` | `88 ff` |

Linux readback confirmed both enabled and disabled values. After a standard V4L2 stream stopped, sleep began about 5.3 seconds later with either a 30- or 120-second setting. With the timer disabled, the camera stayed awake for the 12-second idle check. In a continuous standard stream the camera stayed awake for a 34-second check with the 30-second setting. Repeating the stream-stop test with both values of the SDK's `cameraSetDisableSleepWithoutStreamU` command gave the same 5.3-second result on this firmware. The stored timeout and the delay after stopping a stream need separate measurements.

The protocol accepted and returned 15, 37, 45, 60, 61, 90, 150, 299, 300, 450, 599, 601 and 900 seconds without rounding. The negative values −37 and −450 also survived readback, and a second V4L2 handle read the stored 37 seconds. In timed tests with 15 and 37 seconds selected, the camera stayed awake through 18 and 40 seconds of continuous streaming, respectively, then slept about 5.3 seconds after each stream closed.

In a separate Linux test with preview left off, the user timed 15, 30, 45 and 60 seconds and saw the camera LED turn off within about two seconds of the selected interval. This tests idle countdown behavior separately from closing an active stream.

The bundled SDK declares `cameraSetSuspendTimeU` with a 32-bit argument and documents a range of −65,535 to 65,535 seconds. Both bundled Linux SDK versions copy only the low 16 bits into the two-byte argument. On the Meet SE 2, selector 6 stored sample values from 1 to 32,767 exactly, as well as 0 and negative values down to −32,768. Increasing the argument length to four bytes kept only the low 16 bits, as independently verified through the getter below. [Bundled SDK declaration](../sdk/include/dev/dev.hpp)

#### 32-bit Auto Sleep command

The bundled SDK binaries also export `cameraSetAutoSleepTimeR(unsigned int)` and `cameraGetAutoSleepTimeR(unsigned int &)`. The Meet SE 2 accepted their framed commands through Extension Unit 2, selector 2, using the same 60-byte transfer as manual sleep/wake. The four bytes in the argument and reply preserve signed timer values on this firmware.

| Operation | Header flag at byte 1 | Command bytes at offsets 8–11 | Argument or reply |
|---|---|---|---|
| Get timer | `01` | `0a 02 82 a1` | No argument. Read the matching selector 2 `GET_CUR` reply. |
| Set timer | `25` | `0a 02 c2 a1` | Argument length `04 00`, argument CRC (LE16), signed LE32 seconds |
| Get timer reply | `29` in the captured reply | `02 0a 82 a1` | Argument length `04 00`, argument CRC (LE16), signed LE32 seconds |

Use a 12-byte header and the same sequence and CRC-16/USB rules as the Sleep command. For the setter and Get reply, offsets 12–19 contain the argument block. The CRC covers all eight bytes with offsets 14–15 zeroed. The reply header length is 12 even when an argument follows. Verify the reply command, sequence and both CRCs before accepting the timer value.

| Framed setter value and matching framed readback | Selector 6 status at offsets `0x0a`–`0x0b`, interpreted as signed LE16 |
|---:|---:|
| 32,767 | 32,767 |
| 32,768 | −32,768 |
| 65,535 | −1 |
| 65,536 | 0 |
| 65,537 | 1 |
| −65,535 | 1 |
| −65,536 | 0 |
| −65,537 | −1 |

The separate command stored the full documented range at the tested boundaries and accepted the sample values immediately outside it. With preview already off, the framed value 5 put the camera to sleep in 7.1 seconds by device status and 7.32 seconds in the user's LED check. The framed value −65,531 kept the camera awake through a 30-second check, although selector 6 also reported 5 for this value. The test restores the initial sleep state after the observation window. If the camera began asleep, its LED can turn off during that cleanup step. The maximum interval the firmware will actually count down remains unmeasured.

The Linux GUI probes the framed getter at connection time. With framed support, it uses the framed setter and getter and caps entries at the documented 65,535 seconds (18 h 12 min 15 s). It uses the signed 16-bit timer and a 32,767-second limit when the framed getter is unavailable. The hours, minutes and seconds fields adjust their limits to keep the total within the supported range. Switching Auto Sleep off stores the negative duration so it can be restored when the timer is enabled again.

### Microphone during sleep

Selector 6 accepts `13 01 01` to keep the microphone active during sleep and `13 01 00` to stop it during sleep. Zero-fill the rest of the 60-byte payload. Status byte `0x10` reports `00` or `01`. The separate USB-audio enable flag in status byte `0x22` is unaffected.

While the camera streamed the sleep image on Linux, direct ALSA capture returned stereo PCM and picked up a reference tone with the sleep microphone enabled. After switching it off, capture returned no PCM in five seconds. After waking the camera, ALSA supplied PCM again with the sleep microphone setting still off.

### Verified HDR control

For Extension Unit `0x02`, selector `0x06`, send `SET_CUR` with a 60-byte payload. Bytes 0–2 are `01 01 01` for On and `01 01 00` for Off. The first byte is the HDR opcode, the second is the one-byte argument length, and the third is the value. Zero-fill bytes 3–59. The raw USB request uses `bmRequestType=0x21`, `bRequest=0x01`, `wValue=0x0600`, `wIndex=0x0200`, and `wLength=60`. The Linux GUI sends it with `UVCIOC_CTRL_QUERY` through the V4L2 capture node. [Linux implementation](../src/gui/V4l2Backend.cpp)

Read the same selector with `GET_CUR` (`bmRequestType=0xa1`, `bRequest=0x81`). The verified status block starts with `0x27`. Byte offset `0x06` is `0x00` for Off or `0x01` for On. On the Meet SE 2, readback followed Off → On → Off during live 1080p/60 capture. The setting also remained On in the status block during a separate 100 fps stream test. This confirms the stored setting, and OBSBOT specifies HDR output only at 60 fps or below. The GUI preserves the setting and disables its HDR toggle during 100 fps preview. [Related-model command reference](https://github.com/Domatix/obsbot-control/blob/main/docs/PROTOCOL.md) · [OBSBOT HDR and frame-rate note](https://www.obsbot.com/news/meet-se-2-launch)

Switching straight from 100 fps to 60 fps and toggling HDR during stream startup produced a USB protocol error and a device disconnect on the test unit. Waiting for the 60 fps stream to settle allowed the toggle to succeed. A subsequent standard-stream test also triggered a USB disconnect when enabling HDR between closing and immediately reopening 1080p60. Linux reported a failed UVC commit and the webcam returned on the same port with a new address. With three seconds between the write and stream changes, the camera completed an Off → On → Off sequence. The GUI allows the standard stream to settle before changing HDR and defers a requested preview start for three seconds after a change.

In a fixed room scene, the fifth and 95th luminance percentiles measured 19/71 → 17/55 → 21/76 for HDR Off → On → Off. Each pair averages 120 decoded frames after startup, in 8-bit units. This detects an image response to the control. A calibrated high-contrast target would be needed to measure dynamic range.

### Verified AI auto-framing control

OBSBOT Center sends a 60-byte `SET_CUR` to Extension Unit `0x02`, selector `0x06`. Byte 0 is the opcode and byte 1 is the argument length. The setup packet uses `bmRequestType=0x21`, `bRequest=0x01`, `wValue=0x0600`, `wIndex=0x0200`, and `wLength=60`. Zero-fill the payload after the listed prefix.

| OBSBOT Center setting | Payload prefix | Active status at offsets `0x18`, `0x1c`, `0x20` |
|---|---|---|
| Off | `00 01 00` | `00 00 00` |
| Group | `0d 02 00 ff` | `00 ff ff` |
| Single Close-Up (landscape) / Single Body (portrait) | `0d 02 01 00` | `01 00 10` |
| Upper Body | `0d 02 01 01` | `01 01 11` |

The initial toggle capture saw `00 01 02` for On while OBSBOT Center showed Group. The mode-specific `0d` commands each enable framing and select the requested mode with a single write. Linux confirmed all three commands and their readback during live 1080p60. The app uses a mode-specific command when the checkbox is enabled or the selected mode changes while framing is on. A selection made while framing is off is saved as a preference.

The portrait capture confirmed that OBSBOT Center sends `0d 02 01 00` for **Single Body** and `0d 02 01 01` for **Upper Body**. The same single-person framing setting applies in both orientations. The app displays **Single Body** when the device reports portrait and preserves the existing `meet_se2_framing_mode=close_up` setting for configuration compatibility. [OBSBOT framing modes](https://www.obsbot.com/obsbot-meet-se-full-hd-webcam/faq)

Status offset `0x0c` was `0x00` in landscape, `0x02` on one portrait side, and `0x05` on the opposite side. The tested portrait MJPEG feed still carried full-width `1920 × 1080` frames. The app rotates landscape-shaped input 90° counterclockwise for `0x02` and 90° clockwise for `0x05`. The processed portrait frame dimensions are transposed for display and snapshots. During live preview, the app schedules background orientation reads every 250 ms and skips a poll if the previous read is still running. The **Lock rotation** button holds the applied image rotation while physical orientation and framing mode continue to update.

With the camera still in portrait on Linux, the GUI selected Group, Single Body and Upper Body, confirmed each selection from the device, and switched Single Body off and back on. The on/off and mode commands were the same as in landscape.

Read the selector with `GET_CUR` (`bmRequestType=0xa1`, `bRequest=0x81`). The 60-byte status block starts with `0x27`. The mode bytes in the table distinguish Off and the three selections. Status offset `0x11` can read `0x00` with framing configured or remain `0x01` after the mode bytes show Off. It can also alternate between `0x01` and `0x03` during framing. Use the mode bytes first when synchronizing the checkbox. Tested mode changes at 1080p60 left HDR enabled. [Linux implementation](../src/gui/V4l2Backend.cpp)

The camera reported its existing On setting while switching to direct 1080p100 preview and continued reporting On after an Off write. On return to 1080p60, resending the current mode before changing it restored the toggle without a USB reset. The GUI disables the toggle during direct 100 fps capture, reapplies the current framing setting once a standard preview has settled, and allows another change after the camera has had time to apply it.

A GUI test applied a saved Group selection on startup, confirmed readback for all three selections, and kept Upper Body through a 60 → 100 → 60 fps transition. It also saved and reloaded Group as the preferred mode with framing off and then enabled it again. The camera remained attached at the same USB address.

In the Linux 1080p60 reproduction, Group cropped in and the user reported that the crop did not follow their movement. The status byte stayed at `0x03` outside an explicit Off → On toggle, which accounted for the only host writes in that capture. The user then selected Upper Body in OBSBOT Center and confirmed the crop followed their movement. Status readback establishes which mode the camera is using. Visible subject tracking requires a live preview check.

### Auto-framing and zoom gestures

Hold an open palm beside the face with fingers spread to toggle AI Auto Framing. The camera LED flashes twice, then stays purple when framing is on or green when it is off. With AI Auto Framing off, hold the index finger up and the thumb out with the other fingers curled to toggle gesture zoom. The default is 2×. OBSBOT Center can set the gesture zoom from 1× to 4×. [Meet SE 2 User Manual, pages 6–7](https://resource-cdn.obsbothk.com/download/obsbot-meet-se-2/manual/OBSBOT%20Meet%20SE%202%20User%20Manual_ENv1.0.pdf#page=7) · [OBSBOT gesture zoom requirement](https://www.obsbot.com/news/meet-se-2-launch)

OBSBOT Center writes a 60-byte `SET_CUR` to Extension Unit `0x02`, selector `0x06` using setup bytes `21 01 00 06 00 02 3c 00`. The open-palm switch sent `20 05 00 02 01 c8 00` for Off and `20 05 01 02 01 c8 00` for On. The opcode is `0x20`, followed by argument length `0x05`. The five argument bytes contain auto-framing gesture enable, gesture framing mode, gesture zoom enable and the LE16 gesture zoom ratio in hundredths. The remaining 53 bytes are zero. This command writes the settings together, so read the other fields before changing one.

The same selector's 60-byte `GET_CUR` response packs the gesture settings as LE16 at offsets `0x26`–`0x27`. Bit 0 enables the open-palm gesture, bits 1–2 select the gesture framing mode, bit 3 enables gesture zoom, and bits 4–15 hold its ratio in hundredths. Off read back as `8c 0c`, and On read back as `8d 0c`, both with mode 2, gesture zoom enabled and a ratio of 200. The 2.00× value corresponds to `c8 00` in the write. [Bundled SDK gesture status fields](../sdk/include/dev/dev.hpp)

In a separate Windows trace, two open-palm gestures changed the active framing mode bytes `0x18`, `0x1c`, `0x20` from `00 00 00` to `01 01 11` (Upper Body) and back. OBSBOT Center sent no framing writes during either gesture. The existing status readback can therefore synchronize the framing checkbox with gesture-driven changes.

At 1080p60 on Linux, the **Enable Auto-Framing Gesture** checkbox switched the camera Off and back On. Both reads preserved gesture framing mode 2 and reported gesture zoom enabled at 2.00×. With the gesture enabled, two open-palm gestures switched both the camera and the separate **Enable Auto-Framing** checkbox On and back Off. [Linux implementation](../src/gui/V4l2Backend.cpp)

The **Enable Zoom Gesture** checkbox and its zoom amount use the same command. Linux and Windows captures verified these independent changes with the open-palm gesture enabled and gesture framing mode 2. Payload bytes after each listed prefix are zero.

| Change | Write prefix | Packed status at `0x26`–`0x27` | Capture |
|---|---|---|---|
| Gesture zoom Off at 2.00× | `20 05 01 02 00 c8 00` | `85 0c` | Windows and Linux |
| Gesture zoom On at 2.00× | `20 05 01 02 01 c8 00` | `8d 0c` | Windows and Linux |
| Set gesture zoom to 1.00× | `20 05 01 02 01 64 00` | `4d 06` | Linux |
| Set gesture zoom to 2.25× | `20 05 01 02 01 e1 00` | `1d 0e` | Windows |
| Set gesture zoom to 2.50× | `20 05 01 02 01 fa 00` | `ad 0f` | Windows |
| Set gesture zoom to 3.25× | `20 05 01 02 01 45 01` | `5d 14` | Linux |
| Set gesture zoom to 4.00× | `20 05 01 02 01 90 01` | `0d 19` | Linux |

The Linux GUI read both switches and the amount from the camera after USB passthrough was released. The live preview test restored the original 2.00× setting and confirmed the two gesture switches preserve each other's values. The zoom amount remains stored when its switch is Off.

In Windows preview with Auto Framing off and gesture zoom set to 2.00×, the L gesture zoomed in and the next gesture restored the original crop. The zoom status at offsets `0x04`–`0x05` changed from `00 00` to `04 00` and back without a host zoom write. Status offset `0x11` changed to `0x03` during zoom. The framing mode bytes stayed at `00 00 00`. Use the framing mode bytes to distinguish gesture zoom from active framing.

After setting 2.50× in OBSBOT Center and returning the webcam to Linux, the GUI displayed the retained 2.50× value. During live 1080p60 preview, two L gestures changed the camera's zoom and restored the original crop. Both the Extension Unit zoom status and the standard V4L2 absolute zoom control returned to their starting value of zero.

## Standard V4L2 controls

The following values came from `v4l2-ctl --list-ctrls-menus` on the Meet SE 2. Query the device at runtime for control availability, ranges and steps. The ranges below describe V4L2 values, so the gain range, for example, does not specify an ISO scale.

| Control | V4L2 ID | Reported values |
|---|---|---|
| Brightness, contrast, saturation, hue | `0x00980900`–`0x00980903` | 0–100, step 1 |
| Auto white balance | `0x0098090c` | 0 or 1 |
| Red and blue balance | `0x0098090e`, `0x0098090f` | 0–2048, step 1 |
| Gain | `0x00980913` | 1–128, step 1 |
| Power-line frequency | `0x00980918` | 0 disabled, 1 for 50 Hz, 2 for 60 Hz |
| White-balance temperature | `0x0098091a` | 2000–10000 K, step 100 K |
| Sharpness and backlight compensation | `0x0098091b`, `0x0098091c` | 0–100 and 0–18, step 1 |
| Exposure mode and exposure time | `0x009a0901`, `0x009a0902` | Mode 0 auto, 1 manual, 3 aperture priority. Time 1–2500, step 1. |
| Absolute pan and tilt | `0x009a0908`, `0x009a0909` | −648000 to 648000, step 3600 |
| Absolute focus and continuous autofocus | `0x009a090a`, `0x009a090c` | Focus 0–100, step 1. Autofocus 0 or 1. |
| Absolute zoom | `0x009a090d` | 0–12, step 1 |

The driver marked manual focus, color balance and exposure time inactive when their automatic modes were enabled. [Existing V4L2 controls in the app](../src/gui/V4l2Backend.cpp)

For exposure and anti-flicker, the app enumerates the actual V4L2 menu entries with `VIDIOC_QUERYMENU`. The Meet SE 2 advertised Auto, Manual and Aperture Priority for exposure, and Disabled, 50 Hz and 60 Hz for anti-flicker. In a live 1080p60 test, switching to Manual made exposure time writable, and 2.5, 10.0 and 25.0 ms requests read back as 25, 100 and 250 in V4L2’s 100 µs units. Both anti-flicker frequencies read back in Auto and Manual. The app saves a manual shutter preference separately so auto-exposure readings cannot overwrite it. [Linux exposure controls](https://www.kernel.org/doc/html/v4.19/media/uapi/v4l/extended-controls.html)

A GUI test restored saved exposure settings at startup, switched Auto → Manual while retaining the manual shutter value, and changed shutter from 7.5 to 6.0 ms and anti-flicker from 50 to 60 Hz during direct 1080p100 preview. The camera reported both values after returning to 1080p60, and the test profile saved and reloaded them.

A Linux control sweep verified brightness, contrast, saturation, hue, shutter, gain, sharpness, backlight compensation, anti-flicker, Kelvin and red/blue balance readback, manual focus and digital pan/tilt/zoom. In the current room, average row-banding residuals during Disabled → 50 Hz → 60 Hz → Disabled measured 0.11 → 0.07 → 0.11 → 0.11 on an 8-bit scale. This scene showed little banding to begin with. A controlled flickering light source is needed to compare suppression reliably.

### Gain and sharpness

On USB revision `0x0510` at 1080p60 with HDR enabled, Linux accepted and read back gain in Auto, Aperture Priority and Manual Exposure. The driver reported gain as writable in all three modes. In Manual at a fixed 2.5 ms shutter, gain 1 → 16 → 1 changed the median frame luminance from 12.8 → 46.4 → 12.3 on an 8-bit scale. The image changed by less than one luminance level when comparing gains 1 and 128 in Auto or gains 1 and 16 in Aperture Priority after settling.

Sharpness settings 0, 50 and 100 read back in Auto and Manual Exposure. With focus fixed, increasing sharpness from 0 to 100 raised the mean local luminance gradient from 3.66 to 6.99 in Auto and from 3.99 to 7.11 in Manual at 10 ms and gain 16. Returning sharpness to 0 brought both measurements near their starting values. Each measurement is the median of seven sampled frames. The test restored the original gain, sharpness, shutter, exposure mode and autofocus settings.

The GUI exposes both controls under **Camera Image → Image Controls** using the range and step reported by V4L2. Gain is editable in Manual Exposure. The optional `v4l2_gain` preference is reapplied alongside the shutter when entering Manual. Sharpness uses the optional `v4l2_sharpness` preference and remains editable in Auto, Aperture Priority and Manual. A 1080p60 GUI test saved gain 16 and sharpness 0, then reloaded the profile with Auto active and verified that selecting Manual restored gain 16 and the saved 7.5 ms shutter. The test also opened an older profile without either key and restored the camera's starting settings after testing.

### Backlight compensation

V4L2 control `0x0098091c` advertises values 0–18 in steps of 1, with a default of 9. At 1080p60 the camera accepted and read back all tested values in Auto, Aperture Priority and Manual Exposure. The following measurements compare fixed dark and bright parts of the scene on an 8-bit luminance scale with HDR off.

| Exposure mode | Dark region at 0 → 9 → 18 | Bright region at 0 → 9 → 18 |
|---|---|---|
| Auto | 16.0 → 81.8 → 108.7 | 41.7 → 136.5 → 166.5 |
| Aperture Priority | 9.0 → 73.4 → 107.5 | 25.4 → 125.9 → 164.8 |
| Manual at 10 ms and gain 16 | 155.9 → 155.9 → 155.6 | 210.3 → 210.3 → 210.4 |

Returning to 0 dimmed both regions in Auto and Aperture Priority. With HDR enabled, repeating 0 → 18 → 0 also changed both regions in Auto. The Manual test at 5 ms and gain 16 varied by less than one luminance level. These tests measured exposure changes across the frame.

The GUI exposes **Backlight compensation** under **Camera Image → Image Controls** in Auto and Aperture Priority. Its optional `v4l2_backlight_compensation` preference is applied when entering either mode. A live 1080p60 GUI test verified the endpoints and exposure-mode changes, set compensation to 0 in Auto, saved the profile in Manual, and confirmed that selecting Auto after restart reapplied 0. The tests restored the starting compensation and exposure settings.

### Hue

V4L2 control `0x00980903` advertises 0–100 in steps of 1, with a default of 50. A direct 1080p60 capture with white balance fixed at 4800 K confirmed the changes in the physical camera feed. In Manual Exposure at 6 ms and gain 16, the median chroma angle in the colored regions shifted roughly −40° at Hue 0 and +20° at Hue 100 relative to Hue 50. Both returns to 50 brought the chroma angle within 1° of the baseline. Auto Exposure showed a similar response. The test scene's brightness also changed at the extremes. These angles describe the measured output. The V4L2 setting uses the camera's raw units.

The GUI exposes **Hue** under **Camera Image → Image Controls** and stores it as the optional `v4l2_hue` preference. The control uses the runtime bounds and step. The configuration parser preserves signed values for drivers with signed ranges. A live 1080p60 GUI test verified both endpoints, saved Hue 0, and confirmed the camera read back 0 after restart. The test restored the starting Hue and exposure settings.

### Manual red and blue white balance

The Meet SE 2 exposes red and blue balance through `V4L2_CID_RED_BALANCE` and `V4L2_CID_BLUE_BALANCE`, each with a range of 0–2048, a step of 1 and a default of 1024. With Auto White Balance enabled, V4L2 reported both controls inactive and rejected writes. With Auto off, independently raising red or blue by 300 visibly changed the corresponding channel relative to green in a direct 1080p60 capture.

The three white-balance commands address Processing Unit 3 on interface 0. Each uses `SET_CUR` with `bmRequestType=0x21`, `bRequest=0x01` and `wIndex=0x0300`.

| Control | `wValue` | Payload |
|---|---|---|
| Temperature | `0x0a00` | LE16 Kelvin, for example `c0 12` for 4800 K |
| Auto White Balance | `0x0b00` | `00` manual or `01` automatic |
| Red and blue balance | `0x0c00` | LE16 blue then LE16 red. For blue 1348 and red 1385, send `44 05 69 05`. |

Temperature and component readbacks retain their respective numbers when the other control is written. An optical test alternating the same Kelvin value and the same red/blue pair showed that each write selects its corresponding adjustment, even when its numeric value has already been stored. A single `VIDIOC_S_EXT_CTRLS` request with both component IDs produced one four-byte USB write. The app uses that transaction to apply both channels together. [Linux V4L2 extended control API](https://docs.kernel.org/userspace-api/media/v4l/vidioc-g-ext-ctrls.html)

The GUI adds **Manual (Red/Blue)** to **Camera Image → White Balance** for V4L2 cameras with both writable controls. The optional `v4l2_red_balance` and `v4l2_blue_balance` preferences retain the pair separately from `white_balance_kelvin`. The selected mode is saved as `white_balance=manual_channels`.

A live 1080p60 GUI test switched from Auto to Red/Blue, edited both channels, and switched to Kelvin and back. Reopening the preview kept the selected mode. Restarting the app restored the saved red/blue pair, and switching to Kelvin restored the separate 6200 K test preference. The test returned the camera to its original 4800 K setting and channel values afterward.

## Built-in microphone

The Linux host enumerates the Meet SE 2 as a USB Audio Class 1.0 capture device. Interface 3, alternate setting 1, carries stereo signed 16-bit PCM at 32,000 Hz on endpoint `0x85`. AudioControl interface 2 exposes Feature Unit 4 with master mute and volume. Its two channel entries advertise no additional controls.

The ALSA mixer for the microphone exposed the capture channel map, `Capture Volume Capture Switch` and `Capture Volume Capture Volume` (0–100 on the tested unit). Noise reduction and automatic gain are separate from these mixer controls. OBSBOT lists both features for the microphone. [OBSBOT Meet SE 2 specifications](https://www.obsbot.com/obsbot-meet-se-full-hd-webcam/specs)

The ALSA mixer read back a disabled capture switch and a volume of 50 in separate tests. With the switch disabled, the raw PCM stream still contained a low-level signal (RMS 0.98 in signed 16-bit units). Muting the PipeWire source produced all-zero samples. Both mixer controls were restored after the test.

### Microphone noise reduction

OBSBOT Center writes to Extension Unit 2, selector 6. The 60-byte `SET_CUR` setup bytes are `21 01 00 06 00 02 3c 00`. The payload starts with opcode `0x0a`, argument length `0x01`, and the selected level. The remaining 57 bytes are zero. Status byte `0x08` in the same selector's `GET_CUR` response reports the level.

| OBSBOT Center setting | Write prefix | Status byte |
|---|---|---|
| Off | `0a 01 00` | `00` |
| Weak | `0a 01 01` | `01` |
| Medium | `0a 01 02` | `02` |
| Strong | `0a 01 03` | `03` |

### Microphone Auto Gain

OBSBOT Center uses the same Extension Unit 2 selector and setup packet. Auto Gain Off starts with `17 01 00`, and On starts with `17 01 01`. The remaining 57 bytes are zero. Status byte `0x19` reports `00` or `01`. The Windows trace confirmed the settings through the vendor selector and provided no AudioControl writes for these changes.

Linux replay confirmed all four noise reduction levels and both Auto Gain values through status readback during 1080p60 preview. A direct ALSA capture received stereo PCM at 32,000 Hz from the built-in microphone. This establishes control readback and audio delivery. The fixed-speaker test below measures the response to one test signal.

The GUI exposes **Noise reduction** and **Auto Gain** under **Camera Image → Microphone**. A live GUI test set all four levels, switched Auto Gain off and on, and verified that restarting the app read the device's retained values. PCM capture succeeded at both settings tested during the GUI sessions. The test restored Weak and Auto Gain on.

With video closed, a separate direct ALSA test stayed in the running PCM state for three seconds without returning samples. The capture switch was unmuted before and after the check. The same PCM setup delivered samples while the webcam was streaming video.

### Microphone Radio Distance

OBSBOT Center uses Extension Unit 2, selector 6, with the same 60-byte `SET_CUR` setup packet as the other microphone settings. The payload is opcode `0x1b`, argument length `0x01`, and the distance value, followed by 57 zeros. The low nibble of status byte `0x22` reports the distance. The microphone was enabled throughout the distance test, so its enable bit was set in each reading below.

| OBSBOT Center setting | Write prefix | Status byte `0x22` |
|---|---|---|
| Close | `1b 01 00` | `10` |
| Standard | `1b 01 01` | `11` |
| Far | `1b 01 02` | `12` |

Two Windows cycles produced identical commands and readbacks. Linux replay during 1080p60 preview confirmed all three values and preserved the Noise Reduction and Auto Gain settings. The test restored Close. The GUI reads the device's current distance under **Camera Image → Microphone → Radio Distance**.

A live 1080p60 GUI test selected each mode and received stereo PCM in all three. After reconnecting, the GUI read the retained Far value and then restored Close. The test confirmed audio delivery. A controlled comparison of pickup between the three modes remains open.

### Disable Microphone

OBSBOT Center sends a 60-byte `SET_CUR` to Extension Unit 2, selector 6, with setup bytes `21 01 00 06 00 02 3c 00`. The payload is opcode `0x1c`, argument length `0x01`, and the USB audio enable value, followed by 57 zeros. Bit 4 of status byte `0x22` in the selector's `GET_CUR` reply reports whether USB audio is enabled. The Radio Distance nibble is independent. [Bundled SDK status fields](../sdk/include/dev/dev.hpp)

| Disable Microphone checkbox | Write prefix | Status byte `0x22` with Radio Distance at Far |
|---|---|---|
| Checked | `1c 01 00` | `02` |
| Unchecked | `1c 01 01` | `12` |

Both writes triggered a USB disconnect, followed about 15–16 seconds later by re-enumeration with the same VID/PID (`3564:ff09`) and a new USB address on the same port. The Linux host saw four interfaces with audio enabled and two video interfaces with audio disabled. Disabling removed the ALSA capture device, and re-enabling restored it. This setting changes which USB interfaces the camera exposes.

The GUI asks for confirmation before either change under **Camera Image → Microphone → Disable Microphone**, reconnects to the Meet SE 2 on the same USB port, and reads back the microphone state after it returns.

A Linux GUI test canceled each change and confirmed the existing USB connection stayed active. After confirming each change, the 1080p60 preview resumed in about 18 seconds. ALSA stereo PCM capture worked before disabling and after re-enabling. Radio Distance, Noise Reduction and Auto Gain retained their values. A further test held the returning video node open for 2.4 seconds to simulate desktop enumeration. The application retried preview startup and recovered both times in about 19–20 seconds.

### Fixed-speaker test on Linux

During live preview, a 1379 Hz tone played at fixed output gain. A one-second stereo capture from the webcam through PipeWire supplied the samples for each measurement. The median tone amplitude in 50 ms windows, in signed 16-bit sample units, was 75.73 → 2.67 → 0.46 → 0.51 → 40.02 for noise reduction Off → Weak → Medium → Strong → Off. With the speaker in one position, Close → Standard → Far → Close measured 0.01 → 3.87 → 135.44 → 0.01. These figures describe the response in this room. Physical pickup distances still need a calibrated source at known positions. With noise reduction Off and Radio Distance at Far, switching Auto Gain Off → On → Off → On changed the measured tone amplitude from 90–102 to 448–449, back to 98–99, and then to 448–492. Muting the capture source produced digital silence.

## Linux porting candidates

These are gaps in this app's Meet SE 2 support. Some have standard Linux controls or work in the camera itself. The remaining work is exposing the controls or verifying how the camera configures them.

| Feature | What is available today | What to test next |
|---|---|---|
| Sleep background | Linux supports Sleep, Wake, Auto Sleep, and the microphone setting during sleep. | Capture selection and upload separately if custom sleep backgrounds are needed. |
| Camera-native orientation and mirroring | The app rotates portrait frames and can mirror the processed image. | Capture any explicit camera-side orientation or mirror setting offered in Center. Verify the camera-side change in a second capture app. |
| Built-in microphone configuration | The Linux app exposes Noise Reduction, Auto Gain, Radio Distance and Disable Microphone. The fixed-speaker test confirmed a level change for each distance setting. | Measure pickup at known physical distances with a calibrated source. |
| High-Resolution Mode | OBSBOT describes this separate mode as favoring higher resolutions at up to 60 fps in third-party apps. It was greyed out during the Windows test, so there is no attributed toggle trace. | Capture both positions when Center allows a toggle. Compare the USB descriptors and frame negotiation after reconnect. This toggle was unnecessary for the verified direct 1080p/100 negotiation. |
| 1080p/100 in OBS and other webcam clients | The GUI captures the rate directly. The optional native OBS source also receives decoded frames through the shared direct USB capture path. Standard V4L2 enumeration still lists 60 fps for the physical node. | Measure the generic virtual output with a real v4l2loopback device, including receiver frame timestamps and duplicates. |

Native mirroring and the separate High-Resolution Mode still need an attributed command. The GUI rotation, rotation lock and horizontal mirror were checked against a synthetic four-color image.

A separate OpenGL check rendered a 96 × 72 color pattern through each of the 16 Creative FX adjustments independently. Every adjustment changed the processed output, minimum saturation made all 6,912 pixels gray, and resetting the effects restored the baseline pixel for pixel. These adjustments operate on the host.

The vendor's beauty filters, background replacement, eye-contact effects, teleprompter and notes are OBSBOT Center features. Investigate those through the host video or application pipeline. [Meet SE 2 launch and feature descriptions](https://www.obsbot.com/news/meet-se-2-launch) · [Vendor resolution and frame-rate table](https://www.obsbot.com/obsbot-meet-se-full-hd-webcam/specs) · [Meet SE 2 sleep and gesture features](https://www.obsbot.com/store/products/meet-se?product_id=6f0ff17008a94)

## Recording future controls

1. Record the model, USB ID, USB revision, firmware version, OBSBOT Center version, preview format and starting setting. Capture a short idle baseline, then change one control in both directions.
2. Use physical USB passthrough for the Windows guest and capture the webcam on the Linux host with `usbmon`. Save endpoint-zero control transfers for the webcam's current bus and address. VirtualBox's built-in trace captured the USB setup headers and replies in this session but omitted the outbound vendor payload bytes needed to reproduce the writes. [Linux usbmon documentation](https://docs.kernel.org/usb/usbmon.html)
3. Record the exact request and response, the Extension Unit and selector, the data length, byte order, any checksum, the visible effect and whether the setting survived reconnect. Validate a Linux readback before adding a GUI control.

Keep raw captures local. Record only the sanitized bytes and observations needed to reproduce each feature in this document. Device identifiers beyond VID and PID and incidental audio or video are unnecessary for the protocol reference.
