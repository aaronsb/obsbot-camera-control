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

Releasing each source restored standard 1080p60 V4L2 capture. With the OBS project set to 100 fps, its filter received about 100 fps even with a 720p120 or 720p150 camera source. A simulated device separately verified the virtual camera's YUYV byte order, odd-width padding, negotiated format checks, rate changes and bounded queuing.

The direct OBS source retries while visible and keeps the selected physical USB port. An isolated libobs test held the V4L2 capture interface open and released it after the OBS source started. OBS received video about 3.8 seconds after release. Toggling the microphone in both directions also triggered two real USB restarts. The same OBS source resumed 1080p100 about 1.7 and 2.3 seconds after Linux saw the camera return. Frame timestamps stayed increasing, and the original microphone setting was restored. Hiding the source stopped retries and returned the interface to V4L2. A separate test destroyed a source while its selected port was missing and confirmed that it left the available camera free.

**Auto Rotate** in the direct OBS source reads the orientation from VideoControl every 250 ms while enabled. OBS applies the rotation when rendering the source. A four-color test image confirmed both portrait directions, the raw orientation when the switch was off and retention of the last orientation during an unknown sensor reading. With the physical camera streaming and the two portrait statuses simulated, the OBS filter received approximately 99.5–100.0 fps at 1080p100, 118.0–119.5 fps at 720p120 and 150.0 fps at 720p150 while rendering the source in portrait. [OBS source rotation API](https://docs.obsproject.com/reference-sources#c.obs_source_set_async_rotation)

### Linux virtual camera receiver measurements

On Arch Linux with kernel `7.2.15-arch1-1` and v4l2loopback `0.15.4`, the GUI fed its 1080p100 direct USB preview to `/dev/video42`. The receiver negotiated 1920 × 1080 YUYV with a 3,840-byte stride and a configured rate of 100 fps. The user's `v4l2-ctl` run reported about 98 fps after the first interval.

Two independent V4L2 receiver runs each measured 1,000 frames after a 30-frame warm-up. The first delivered **96.34 fps** and the second **95.85 fps**, with agreement between kernel timestamps and monotonic dequeue times in each run. Frame intervals ranged from 8.1 to 34.9 ms across both runs. Both runs had increasing timestamps, contiguous loopback sequence numbers, the expected buffer size on every frame, and zero consecutive matching full-buffer hashes. The loopback driver's `sustain_framerate` setting was off. The rate measures delivery from the GUI through the loopback device to the receiver.

An ioctl trace confirmed that `v4l2-ctl` allocated two buffers with `VIDIOC_REQBUFS`, then received `ENOTTY` from a `VIDIOC_CREATE_BUFS` probe. Streaming started and buffers dequeued successfully.

## Vendor Extension Unit

The VideoControl interface exposes Extension Unit 2 with GUID `9a1e7291-6843-4683-6d92-39bc7906ee49`. Its descriptor advertises selectors `0x01` through `0x07` with the control bitmap `7f 00`. Read-only Linux `UVCIOC_CTRL_QUERY` tests returned `GET_LEN=60` and `GET_INFO=0x03` for all seven selectors, indicating advertised GET and SET support. The corresponding raw USB requests address `wIndex=0x0200` and `wValue=selector << 8`. Use `UVCIOC_CTRL_QUERY` on the V4L2 capture node for future vendor control tests so the video streaming interface can stay with the Linux driver. [Linux UVC Extension Unit API](https://docs.kernel.org/userspace-api/media/drivers/uvcvideo.html)

| Selector | Observed traffic or queries | Status |
|---|---|---|
| `0x02` | Framed 60-byte writes, plus reads | Used for firmware version, manual sleep/wake and the 32-bit Auto Sleep getter and setter. |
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

### Firmware version read

OBSBOT Center read the firmware version during camera discovery using Extension Unit 2, selector 2. Send a 60-byte `SET_CUR` with setup bytes `21 01 00 02 00 02 3c 00`. The 12-byte request header uses flag `0x01`, a little-endian sequence, and command bytes `0a 0d 08 04`. Zero-fill the remaining bytes. For sequence `1`, the header is `aa 01 01 00 0c 00 c1 50 0a 0d 08 04`.

Poll `GET_CUR` with setup bytes `a1 81 00 02 00 02 3c 00`. The matching reply uses flag `0x29`, the same sequence and command bytes `0d 0a 08 04`. Its argument length is `8` at offsets 12–13, followed by the argument CRC at offsets 14–15. Calculate that CRC over offsets 12–23 with the CRC field zeroed. Offsets 16–19 hold the four version components in reverse order. The bytes `01 0a 03 01` read as `1.3.10.1`. The remaining four argument bytes were zero in the capture.

The Linux CLI read `1.3.10.1` from the camera, matching OBSBOT Center. The GUI uses the same getter in its existing connection status, and the CLI reports the version at startup. USB `bcdDevice` is a separate field. [Linux implementation](../src/gui/V4l2Backend.cpp)

### High-Resolution Mode

OBSBOT Center exposed this setting on firmware `1.4.13.1`. A Windows capture recorded On → Off → On → Off. Each change restarted the camera. The new USB address appeared on the same physical port roughly 16–17 seconds after the write. The VID/PID stayed `3564:ff09`.

Both requests use Extension Unit 2, selector 2, with a 60-byte `SET_CUR` setup packet `21 01 00 02 00 02 3c 00`. Use the normal 12-byte framed header and CRC. The getter uses flag `0x01` with command bytes `0a 02 c2 dc`. Poll the matching sequence with `GET_CUR` (`a1 81 00 02 00 02 3c 00`). The reply uses flag `0x29`, command bytes `02 0a c2 dc` and a one-byte argument at offset 16. A reply of `00` means Off and `01` means On. The setter uses flag `0x25` and command bytes `0a 02 82 dc` with the same one-byte values.

| Mode | Argument block at offsets 12–16 | Webcam formats and measured behavior |
|---|---|---|
| Off | `01 00 e6 3f 00` | MJPEG at 720p, 1080p and 1440p, plus YUYV at 640×360 and 640×480. The Linux direct USB check delivered 1080p at 100.00 fps, 720p at 120.01 fps and 720p at 150.02 fps. |
| On | `01 00 27 ff 01` | MJPEG only, with standard modes at 720p and 1080p up to 60 fps and 1440p up to 30 fps. The Linux direct 1080p probe returned `166666` (about 60 fps). |

The argument CRC covers the five bytes at offsets 12–16 with offsets 14–15 zeroed. The Linux getter verified Off after the final Windows change and USB handoff. The 1440p standard mode remained capped at 30 fps in both settings. [OBSBOT mode specification](https://www.obsbot.com/obsbot-meet-se-full-hd-webcam)

The Linux GUI shows **High-Resolution Mode** under **Camera Image → Advanced Camera Settings** when the supported firmware returns a valid mode. It asks before restarting the webcam, reconnects on the same USB port and checks the setting after reconnecting. When the mode is On, the preview uses the standard formats and omits the direct USB high-frame-rate options.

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

### Sleep background selection

OBSBOT Center on firmware `v1.4.13.1` sent the selection through Extension Unit 2, selector 6, using the 60-byte `SET_CUR` setup packet `21 01 00 06 00 02 3c 00`. Bytes 0–3 contain opcode `0x0e`, argument length `0x02`, Select action `0x00` and the background index. Zero-fill bytes 4–59.

| Background | Payload prefix | Selector 6 status byte `0x1b` |
|---|---|---|
| Black | `0e 02 00 00` | `00` |
| Come back soon | `0e 02 00 01` | `01` |
| Custom | `0e 02 00 03` | `03` |

Read selector 6 with `GET_CUR` setup `a1 81 00 06 00 02 3c 00`. The status block starts with `0x27`. Offset `0x1a` reports available backgrounds. It was `0x03` with the two built-ins and became `0x0b` when a custom image was uploaded. Bits 0, 1 and 3 correspond to the verified indices. Offset `0x1b` is the selected index and can change independently of the availability byte. Index 2 remains unverified.

In a continuous 1080p60 MJPEG stream on Linux, the built-in and custom backgrounds appeared in the raw camera output. Changing the selection while asleep updated the status immediately and left the current sleep image in place. Waking the camera and putting it back to sleep applied the stored selection. The Linux GUI exposes these controls under **Camera Image → Sleep → Background** and sends the commands directly over UVC.

### Custom sleep background upload

On firmware `v1.4.13.1`, OBSBOT Center converted the 1920 × 1080 test image to a 1536 × 864 baseline 4:2:0 JPEG. It uploaded the resulting 22,125 bytes in 434 control transfers carrying image data. The camera stayed on its webcam interface throughout the upload.

Send 60-byte messages through Extension Unit 2, selector 5, with `SET_CUR` setup `21 01 00 05 00 02 3c 00`. Zero-fill unused bytes. All lengths, sequences and checksums are little endian.

| Message | Offsets and contents |
|---|---|
| Reset transfer | Byte 0 is `01`. Send before starting and again at the end. |
| Start | Byte 0 is `00`. At offset 1 write the JPEG length as LE32. At offset 5 write the chunk size `51` as LE16. At offset 7 write the NUL-terminated ASCII path `/app/private/mask3.jpg`. |
| Image data | Byte 0 is `04`. At offset 1 write a one-based LE32 sequence. At offset 5 write the LE16 CRC-16/USB. At offset 7 write the actual chunk size as LE16 and copy that many JPEG bytes at offset 9. |
| Completion reply | Read with `GET_CUR` setup `a1 81 00 05 00 02 3c 00`. Byte 0 is `02` on completion. Offsets 1, 5 and 9 report the final sequence (LE32), the total JPEG length (LE32) and the configured chunk size (LE16). |

Compute the data CRC over bytes 1 through `8 + chunk size`, inclusive, with offsets 5–6 zeroed. The command byte and trailing padding are outside the CRC. Wait about 12 ms after Start before sending image data. After a matching completion reply and the final Reset, selector 6 reports the custom image available and selected.

Linux replay verified upload while awake and asleep and distinguished the original and replacement test images in the raw sleeping feed. A 4:4:4 JPEG passed the transfer checks and produced a solid green image. A baseline 4:2:0 JPEG displayed correctly. The Linux GUI fits JPEG or PNG input inside a 1536 × 864 canvas, fills unused space with black, encodes a baseline JPEG, and uploads it to the one verified custom slot. An upload replaces the image in that slot and selects **Custom** for the next sleep transition.

An offscreen Qt test uploaded two PNGs through the file picker, recovered the Custom selection after reopening the camera, and verified the converted images in the raw sleeping feed. Resetting the transfer after sending only the first chunk of a replacement preserved the previously stored image. The user also verified the custom sleep background on their setup.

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

Status offset `0x0c` reported the following values during a physical rotation test on Linux.

| Webcam position | Status byte | Host rotation |
|---|---|---|
| Upright landscape | `00` | None |
| First portrait side | `02` | 90° counterclockwise |
| Upside-down landscape | `04` | None when camera Auto Orientation is On. The camera applies the 180° correction. |
| Opposite portrait side | `05` | 90° clockwise |

The tested portrait MJPEG feed still carried full-width `1920 × 1080` frames. The GUI transposes the processed dimensions for display and snapshots. During live preview it schedules background orientation reads every 250 ms and skips a poll if the previous read is still running. Unknown status values preserve the last known orientation. **Lock rotation** holds the applied rotation while physical orientation and framing mode continue to update. [OBSBOT orientation FAQ](https://www.obsbot.com/obsbot-meet-se-full-hd-webcam/faq)

#### Auto Orientation on firmware 1.4.13.1

OBSBOT Center's **Auto Orientation** switch was selectable in the retest. The Windows trace captured the Off and On writes on the same USB address. Linux reproduced both settings and confirmed them with the device getter. The camera ended upright with the switch restored to On.

Both requests use Extension Unit 2, selector 2, with the 60-byte `SET_CUR` setup packet `21 01 00 02 00 02 3c 00`. The getter uses flag `0x01` and command bytes `0a 02 82 3e`. Poll `GET_CUR` (`a1 81 00 02 00 02 3c 00`) for the matching sequence with flag `0x29` and command bytes `02 0a 82 3e`. The four-byte little-endian reply argument is `0` for Off and `1` for On. The setter uses flag `0x21` and command bytes `0a 02 c2 3e`, with argument block `04 00 be 07 00 00 00 00` for Off and `04 00 bf fb 01 00 00 00` for On. The setter reply size varied. Use the getter to verify the change.

At 1080p30 with High-Resolution Mode Off, raw Linux MJPEG decoded as `1920 × 1080` in all four physical positions. In the steady portrait comparison, turning Auto Orientation Off left the orientation status at `0x02`. The raw preview stayed sideways while the firmware setting was toggled Off and restored to On. The tested portrait path still needs host rotation.

A separate upside-down test confirmed that Auto Orientation controls the camera's 180° correction. With the camera upright, the tester turned the setting Off and verified readback. After physically turning the camera upside down, the raw image was inverted and status offset `0x0c` still read `0x00`. Restoring the setting to On while holding the same upside-down position corrected the raw image and changed the status to `0x04`. The decoded images correlated at 0.946 after a 180° comparison, versus 0.133 without it. Both streams used `1920 × 1080` frames, with host rotation disabled. Turning the setting Off while the camera was already upside down initially retained the existing correction, so the starting camera orientation matters when testing Off.

The Linux GUI's **Camera Auto Orientation** checkbox reads and changes this firmware setting under **Camera Image → Advanced Camera Settings**. The preview's **Lock rotation** continues to control the host rotation independently.

With the camera still in portrait on Linux, the GUI selected Group, Single Body and Upper Body, confirmed each selection from the device, and switched Single Body off and back on. The on/off and mode commands were the same as in landscape.

Read the selector with `GET_CUR` (`bmRequestType=0xa1`, `bRequest=0x81`). The 60-byte status block starts with `0x27`. The mode bytes in the table distinguish Off and the three selections. Status offset `0x11` can read `0x00` with framing configured or remain `0x01` after the mode bytes show Off. It can also alternate between `0x01` and `0x03` during framing. Use the mode bytes first when synchronizing the checkbox. Tested mode changes at 1080p60 left HDR enabled. [Linux implementation](../src/gui/V4l2Backend.cpp)

The camera reported its existing On setting while switching to direct 1080p100 preview and continued reporting On after an Off write. On return to 1080p60, resending the current mode before changing it restored the toggle without a USB reset. The GUI disables the toggle during direct 100 fps capture, reapplies the current framing setting once a standard preview has settled, and allows another change after the camera has had time to apply it.

A GUI test applied a saved Group selection on startup, confirmed readback for all three selections, and kept Upper Body through a 60 → 100 → 60 fps transition. It also saved and reloaded Group as the preferred mode with framing off and then enabled it again. The camera remained attached at the same USB address.

In the Linux 1080p60 reproduction, Group cropped in and the user reported that the crop did not follow their movement. The status byte stayed at `0x03` outside an explicit Off → On toggle, which accounted for the only host writes in that capture. The user then selected Upper Body in OBSBOT Center and confirmed the crop followed their movement. Status readback establishes which mode the camera is using. Visible subject tracking requires a live preview check.

### Device-side mirror

On firmware `1.4.13.1`, send a 60-byte `SET_CUR` to Extension Unit 2, selector 6, with setup bytes `21 01 00 06 00 02 3c 00`. The payload starts with `14 01 00` for Off or `14 01 01` for On, followed by 57 zero bytes. Selector 6 `GET_CUR` returns the applied value at offset `0x13` of the status block starting with `0x27`.

In one uninterrupted 1920 × 1080 MJPEG capture on Linux, the camera switched Off → On → Off → On → Off. Both On samples matched a horizontal reversal of the baseline more closely than an unchanged, vertically flipped, or 180° rotated baseline. Both Off samples matched the original orientation. Orientation and autofocus priority status stayed unchanged. The decoder recovered from one malformed JPEG packet during the recording. The test restored the original mirror and sleep settings.

The Tracking tab uses a single mirror checkbox. When the camera reports this control, the checkbox reads **Mirror camera output**, uses direct UVC, and reflects the camera's current setting. The device flips the raw video before preview rotation and effects. The GUI hides the Creative FX mirror and suppresses that software flip while native mirroring is available. For cameras without the device control, Tracking shows **Mirror view** and uses the current Creative FX preference.

A Linux Qt test verified the shared checkbox and font size, live device readback, reconnect, suppression of a preselected software flip, and restoration of the software preference when the device control became unavailable.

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

### Global and Face autofocus

On firmware `1.4.13.1`, use Extension Unit 2, selector 2 with the 60-byte `SET_CUR` setup packet `21 01 00 02 00 02 3c 00`. Use the normal 12-byte framed header, flag `0x25`, and command bytes `0a 02 02 36`. The argument is a little-endian 32-bit value with the usual argument CRC. Send `0` for Global (`04 00 be 07 00 00 00 00` at offsets 12–19) or `1` for Face (`04 00 bf fb 01 00 00 00`). Selector 6 status offset `0x0d` reports the applied priority when its status block starts with `0x27`.

The **Autofocus Mode** selector is in **Tracking**, beneath the focus slider and its **Auto** checkbox. The checkbox uses the standard V4L2 continuous autofocus control. The selector uses direct UVC and is disabled during manual focus. The camera retains its selected priority when continuous autofocus is turned off and back on.

A Linux Qt test verified both priorities, manual focus behavior, external writes, and reading the current mode after reconnecting the app. A separate run repeated those checks during a 150-frame V4L2 capture at 1080p30. The camera stayed on the same USB address, and the test restored the initial focus settings. The user also verified autofocus on their setup.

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

### Camera Status Light

On firmware `1.4.13.1`, use the 60-byte Extension Unit 2, selector 6 `SET_CUR` with setup bytes `21 01 00 06 00 02 3c 00`. The payload starts with `1a 01` followed by the level and 57 zero bytes. Level `0` turns the light off, and `1`, `2` and `3` select brightness. Selector 6 `GET_CUR` returns the applied level at status offset `0x21` when the status block starts with `0x27`.

The SDK supplied the initial opcode lead. The Linux app uses direct UVC throughout. A separate framed brightness getter (`0a 12 4d 75`) agreed with selector 6. The SDK-derived separate enable getter (`0a 12 8d 75`) returned a `0x89` error frame with a valid header CRC. The GUI uses level `0` for Off and remembers the last nonzero level in the running app. When the app starts with the light already off, it offers level `2` as the initial brightness.

A Linux Qt test verified all three nonzero levels, Off and On, updates made outside the GUI, and a controller disconnect and reconnect while the light was off. Readback worked in the awake and sleeping camera states without a USB address change. The test restored brightness `2` and the initial sleep state. The user confirmed that the status light works from the Linux GUI. The light output at each brightness level remains unmeasured.

## Linux porting candidates

This inventory compares the controls seen in OBSBOT Center for Windows with the Linux GUI and the direct OBS source.

| Feature | What is available today | What to test next |
|---|---|---|
| Autofocus on/off | The **Auto** checkbox beside **Focus** in the **Tracking** tab uses the standard V4L2 continuous autofocus control. Clearing it enables the manual focus slider. | Already available. Linux readback reported continuous autofocus on. |
| Autofocus mode (Global or Face) | **Tracking → Autofocus Mode** uses the [direct UVC priority control](#global-and-face-autofocus) when continuous autofocus is enabled. | Both priorities pass Linux readback. The user verified autofocus on their setup. |
| Sleep background selection | **Camera Image → Sleep → Background** selects Black, Come back soon or an uploaded Custom image using [direct UVC](#sleep-background-selection). | Verified in the raw Linux stream. The next sleep transition applies the selection. |
| Custom sleep background upload | The GUI uploads JPEG or PNG files to one [custom slot](#custom-sleep-background-upload) using direct UVC on firmware `v1.4.13.1` or later. | Verified after Windows-to-Linux USB handoff, during a Linux stream, and by the user on their setup. |
| Device-side mirror | The Tracking mirror checkbox uses [direct UVC](#device-side-mirror) when available. Creative FX supplies the software fallback. | Linux readback and raw-frame comparisons confirmed the camera-side flip. |
| Camera Status Light and brightness | **Camera Image → Advanced Camera Settings** exposes the [status light and levels 1–3](#camera-status-light) over direct UVC. | The user confirmed the light works. Linux readback is verified for all levels. |
| Firmware Version | The Meet SE 2 GUI and CLI use the direct selector 2 version read. | Linux readback matched OBSBOT Center at `1.3.10.1` and after the update to `1.4.13.1`. |
| Firmware Version Update and Manual Upgrade | OBSBOT Center's automatic update used two MTP transfers, documented below. The Linux app does not implement an updater. | Attribute the commands that enter and advance the update stages. Check whether local file selection uses the same stages. |
| Restore Factory Settings | The SDK declares a factory-reset API. The Linux app does not expose a Meet SE 2 hardware reset. | Treat as a separate test after recording the device settings and custom backgrounds. Determine which settings are reset and whether the device reconnects. |
| Auto Orientation | **Camera Auto Orientation** in the GUI controls the camera's upside-down correction separately from the preview's rotation lock. | The raw portrait stream needs host rotation in both settings. |
| Built-in microphone configuration | The Linux app exposes Noise Reduction, Auto Gain, Radio Distance and Disable Microphone. The fixed-speaker test confirmed a level change for each distance setting. | Measure pickup at known physical distances with a calibrated source. |
| High-Resolution Mode | The GUI confirms the restart and reads the setting after reconnecting. Off makes the direct USB high-frame-rate modes available in the preview. | Available on supported Meet SE 2 firmware from `1.4.13.1`. [Firmware release notes](https://www.obsbot.com/download/obsbot-meet-se/) |
| 1080p/100 in OBS and other webcam clients | The optional native OBS source measured about 99.6 fps. The [virtual webcam receiver](#linux-virtual-camera-receiver-measurements) measured about 96–98 fps at 1080p. Standard V4L2 enumeration still lists 60 fps for the physical node. | Verified on Arch Linux through the direct OBS source and a live v4l2loopback device. |

The GUI rotation, rotation lock and Creative FX horizontal mirror were checked against a synthetic four-color image.

A separate OpenGL check rendered a 96 × 72 color pattern through each of the 16 Creative FX adjustments independently. Every adjustment changed the processed output, minimum saturation made all 6,912 pixels gray, and resetting the effects restored the baseline pixel for pixel. These adjustments operate on the host.

The vendor's beauty filters, background replacement, eye-contact effects, teleprompter and notes are OBSBOT Center features. Investigate those through the host video or application pipeline. [Meet SE 2 launch and feature descriptions](https://www.obsbot.com/news/meet-se-2-launch) · [Vendor resolution and frame-rate table](https://www.obsbot.com/obsbot-meet-se-full-hd-webcam/specs) · [Meet SE 2 sleep and gesture features](https://www.obsbot.com/store/products/meet-se?product_id=6f0ff17008a94)

## Recording future controls

1. Record the model, USB ID, USB revision, firmware version, OBSBOT Center version, preview format and starting setting. Capture a short idle baseline, then change one control in both directions.
2. Use physical USB passthrough for the Windows guest and capture the webcam on the Linux host with `usbmon`. Save endpoint-zero control transfers for the webcam's current bus and address. VirtualBox's built-in trace captured the USB setup headers and replies in this session but omitted the outbound vendor payload bytes needed to reproduce the writes. [Linux usbmon documentation](https://docs.kernel.org/usb/usbmon.html)
3. Record the exact request and response, the Extension Unit and selector, the data length, byte order, any checksum, the visible effect and whether the setting survived reconnect. Validate a Linux readback before adding a GUI control.

Keep raw captures local. Record only the sanitized bytes and observations needed to reproduce each feature in this document. Device identifiers beyond VID and PID and incidental audio or video are unnecessary for the protocol reference.

### Firmware update from 1.3.10.1 to 1.4.13.1

OBSBOT Center's **Update** action transferred two objects over MTP. During the update the webcam re-enumerated twice as **USB Function Filesystem**, then returned as **OBSBOT Meet SE 2**. Each enumeration kept VID:PID `3564:ff09` and used a new USB address on the same physical port. A temporary VirtualBox filter for the VID and PID reattached the camera at each stage while the host recorded its control and bulk traffic. The trace logged 3,369 packets, with zero `usbmon` drops and zero truncated payloads.

In both update stages, interface 0 had class/subclass/protocol `06/01/01`. It exposed `0x04` bulk OUT and `0x85` bulk IN with 512-byte maximum USB packets, plus `0x86` interrupt IN with a 64-byte maximum packet. OBSBOT Center used `SendObjectInfo` (`0x100c`) and `SendObject` (`0x100d`) for each payload. The camera returned MTP response `0x2001` after each `SendObject`.

| Stage | Object name reported in MTP | Payload bytes |
|---|---|---:|
| First update-mode enumeration | `Ugsys_Obsbot_pw209_OA_E_PW209_1.4.13.1_release.bin` | 13,505,024 |
| Second update-mode enumeration | `Obsbot_pw209_OA_E_PW209_1.4.13.1_release.bin` | 64,656,112 |

The vendor download `Obsbot_meetse2_OA_E_PW209_1.4.13.1_release.bin` matched the second MTP object byte for byte. The first MTP object was reconstructed offline from that same download and also matched byte for byte. It retains two unchanged camera modules from the full package. Module `0` is `config` (3,328 bytes), and module `11` is `UPDATERFS.ubi` (13,500,416 bytes). Its module table contains only those entries, in that order, with updated offsets and integrity fields. The bundled SDK's `PkgUg::generateUgsysFwPackage()` calls its package generation and verification routines.

The outer package has magic `0xab20ec98` and a 512-byte header composed of a 256-byte package header and one 256-byte device record. Its camera module starts at offset 512 with magic `0x43414d41`, a 256-byte camera header and a 256-byte record for each module. Module offsets are relative to the camera module's start. All numeric fields in these headers are little endian.

| Record | Fields verified against the two MTP objects |
|---|---|
| Outer package header | Total size at offset 8. MD5 at offset 56 covers the camera module and excludes the 512-byte outer header. |
| Device record | Camera module size at offset 4, CRC-32 at offset 68, and MD5 at offset 72. Both digests cover the entire camera module. |
| Camera header | Header size, total size and module count at offsets 4, 8 and 12. MD5 at offset 20 covers the module payloads and excludes the header and module records. |
| Camera module record | Module ID, size and offset at offsets 0, 4 and 8. MD5 at offset 68 covers that module's bytes. |

Each 256-byte record stores a CRC-32 over bytes 0–251 at offset 252. SHA-256 of the first MTP object is `202b60468c59d10fac749bc737296aec5171a84dcb4fea646b5d85880abfe1b0`. SHA-256 of the second object and the original vendor download is `741b8c893194c5afc67ffb4d814e0a916a9d15f330887cb51ed5c4e460a317e7`.

The normal webcam received selector 2 framed writes with command bytes `0a 02 48 00` and `0a 0d 48 18` before its first disconnect. Center also used vendor MTP operation `0x9701` after object transfer. The observed command order alone does not establish the purpose of each command or the package validation and recovery requirements. The local-file upgrade path has not been captured. [OBSBOT webcam upgrade guide](https://www.obsbot.com/explore/obsbot-center/webcam-firmware-upgrade-manual)

Center's version query on the final USB address returned `1.4.13.1`. The Linux CLI read the same version after USB handoff. The first Linux enumeration after the update listed MJPEG at 1920 × 1080 and 1280 × 720 up to 60 fps, and at 2560 × 1440 up to 30 fps. It no longer listed the two YUYV modes from the pre-update baseline. Standard 1080p30 capture delivered 60 frames. The direct 1080p100 check received a `GET_MIN` interval of `166666` (about 60 fps) for format 1, frame 1, on all 25 attempts and exited before committing a stream. The [subsequent High-Resolution Mode test](#high-resolution-mode) reproduced the format change with the switch On and restored high-frame-rate capture with the switch Off.

### Camera software in the 1.4.13.1 package

- The kernel image identifies ARM Linux `5.10.61` and a SigmaStar toolchain. Its embedded device tree names `INFINITY6C SSC027A-S01A` with compatible string `sstar,infinity6c`. During both MTP stages the camera's USB manufacturer string also reported Linux `5.10.61` and `msb250x_udc`.
- The package contains two byte-identical U-Boot images and two byte-identical kernel images labeled `KERNEL` and `RECOVERY`. The supplied boot configuration defines a NAND layout ending at 128 MiB. It defines separate partitions for the normal system (`ROOTFS`, 48 MiB), the update environment (`UPDATERFS`, 18 MiB), the AI files (`AIFS`, 24 MiB), and device-private and factory data. These are configured partition sizes from the package.
- The UBI images contain UBIFS volumes named `root`, `updater` and `ai`. The `ai` volume contains `libaimeet.so`, model files and separate horizontal and vertical face and body detection configuration. The normal system and update environment both contain USB gadget and MTP software. In the capture, the camera entered a separate MTP USB mode, accepted the full package during the second transfer and returned to UVC operation reporting the new version. [Linux UBI and UBIFS documentation](https://docs.kernel.org/filesystems/ubifs.html)

Model selection in each camera mode, signing and rollback policy, and the meaning of other undocumented controls remain unverified.

### Configuration in the 1.4.13.1 package

- The package module named `config` is a shell script for the updater. It defines the NAND partition layout and updates the boot environment during the final update phase when the layout or boot arguments differ.
- The normal system's `/app/scripts/mount_ubifs.sh` maps `PRIVATE` to `/app/private` and `FACTORY` to `/factory`. The route service uses `/app/private/route` for its runtime data and references `user.json` there. The package contains no image for either partition and no `user.json` in its three included filesystems. The contents of the live file and which camera preferences it holds remain unverified.
- `AIFS.ubi` ships AI configuration under `/cfg/config/common/`. The horizontal and vertical part-detector files define `HAND`, `HEAD` and `FACE` classes. The parameter-store files include tuning for subject tracking, framing zoom and hand-pose detection.
- The normal `/app/bin/camera` executable contains `Remo_AF_GetFocusMode`, `Remo_AF_SetFocusMode` and `auto_focus_priority` strings. The [Global and Face autofocus section](#global-and-face-autofocus) records the priority command verified on Linux.

### On-camera AI model files

The four models below were extracted from `/cfg/models/hisi.Default/` in `AIFS.ubi`. The module digest matched its package record, and each extracted file matched the size in its UBIFS inode. Each file starts with `SGSI` and contains a `SIM2` identifier at offset `0x2004`. The model assignments and input shapes come from `/cfg/config/common/hisiDefault.json`.

| Model | File | Bytes | Configured input (NHWC) |
|---|---|---:|---|
| Face detector | `R20220424FFD_HorVer_sigma377.sim` | 293,440 | `1 × 256 × 256 × 3` |
| Landscape part detector | `R20230228PD_sigma_377.sim` | 1,584,320 | `1 × 224 × 416 × 3` |
| Portrait part detector | `R20240517PDVERT_sigma377.sim` | 1,591,552 | `1 × 416 × 224 × 3` |
| Hand-pose model | `Release20230731HPE96_sigma377.sim` | 1,047,936 | `1 × 96 × 96 × 3` |

The bundled detector test programs are 32-bit ARM executables and reference the SigmaStar MI IPU API and `/dev/mi_ipu`. SigmaStar documents a PC simulator for its float, fixed-point and offline model formats. Compatibility with the Meet SE 2's SSC377 model files and successful host inference remain unverified. [SigmaStar PC simulator documentation](https://git.sigmastar.com.cn/html/sgs_docs/D3/NLSSV01C12/platform/IPU_Toolchain/IPU_Sigdoc_New_EN/docs/module/3_Simulate/Simulate.html)

### Console interface inventory

- The kernel device tree enables the first SoC UART and names `ttyS0` as the Linux console at 115200 baud. The U-Boot configuration also selects serial I/O at 115200 baud. Both `root` and `updater` have a `ttyS0` login entry in `/etc/inittab`. The connector, electrical levels and access procedure were not verified.
- The live webcam advertises a single USB configuration with UVC video and USB audio. Rechecking the firmware update, Auto Orientation and High-Resolution Mode captures found the same webcam interface classes and, during the update, an MTP/PTP interface. None of the captured configurations advertised USB serial or a USB network adapter.
- On a cold power-up, kernel USB monitoring recorded one device addition at `3564:ff09` and the four normal video and audio interfaces. No second enumeration or additional interface appeared in the next 36 seconds. The Linux descriptor cache confirmed one configuration. This test observes interfaces that enumerate on the host during an ordinary power-up.
- Both firmware images include SSH and Telnet startup scripts. Their presence establishes what ships in the firmware. Runtime reachability on this model remains unverified.
