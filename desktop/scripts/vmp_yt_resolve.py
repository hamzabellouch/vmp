#!/usr/bin/env python3
import sys
import json
import subprocess

def resolve_youtube(url):
    try:
        if hasattr(sys.stdout, "reconfigure"):
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        if hasattr(sys.stderr, "reconfigure"):
            sys.stderr.reconfigure(encoding="utf-8", errors="replace")

        # Run yt-dlp with json dump
        cmd = ["yt-dlp", "-J", "--no-warnings", "--flat-playlist", "--", url]
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=35,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        if proc.returncode != 0:
            print(f"ERROR=yt-dlp failed: {proc.stderr.strip()}", file=sys.stderr)
            sys.exit(1)

        data = json.loads(proc.stdout)
        
        # Handle playlist if flat
        if "entries" in data:
            entries = [e for e in data.get("entries", []) if e]
            if entries:
                data = entries[0]

        title = data.get("title", "YouTube Video")
        duration = data.get("duration", 0.0)
        formats = data.get("formats", [])

        # 1. Best Audio Stream (AAC itag 140 or Opus itag 251 or HLS itag 234)
        audio_url = ""
        for preferred_itag in ["140", "251", "250", "249", "139", "234", "233"]:
            for f in formats:
                if str(f.get("format_id")) == preferred_itag and f.get("url"):
                    audio_url = f.get("url")
                    break
            if audio_url:
                break

        if not audio_url:
            for f in formats:
                if f.get("acodec") != "none" and f.get("vcodec") == "none" and f.get("url"):
                    audio_url = f.get("url")
                    break

        # Output metadata
        print(f"TITLE={title}")
        print(f"DURATION={duration}")
        print(f"AUDIO_URL={audio_url}")

        # 2. Dynamic Video Quality Options (100% of actual resolutions and framerates supported by the video)
        video_formats = [f for f in formats if f.get("vcodec") != "none" and f.get("url")]

        # Auto stream: highest quality video
        auto_url = ""
        for f in reversed(video_formats):
            if f.get("url"):
                auto_url = f.get("url")
                break
        if auto_url:
            print(f"QUALITY=Auto|0|{auto_url}")

        # Group by height
        by_height = {}
        for f in video_formats:
            h = f.get("height")
            if not h:
                continue
            by_height.setdefault(h, []).append(f)

        for h in sorted(by_height.keys(), reverse=True):
            candidates = by_height[h]
            # Prioritize highest fps, then best hardware acceleration codec (avc1 for <=1080, vp9 for >1080)
            def score(f):
                fps_val = f.get("fps") or 30.0
                vcodec = str(f.get("vcodec", ""))
                codec_score = 0
                if h <= 1080:
                    if "avc1" in vcodec: codec_score = 3
                    elif "vp9" in vcodec or "vp09" in vcodec: codec_score = 2
                    elif "av01" in vcodec: codec_score = 1
                else:
                    if "vp9" in vcodec or "vp09" in vcodec: codec_score = 3
                    elif "av01" in vcodec: codec_score = 2
                    elif "avc1" in vcodec: codec_score = 1
                return (fps_val, codec_score)

            best_cand = max(candidates, key=score)
            fps_val = best_cand.get("fps") or 30.0
            fps_int = int(round(fps_val))

            if h >= 4320:
                lbl = f"8K {fps_int}fps" if fps_int >= 45 else "8K"
            elif h >= 2160:
                lbl = f"4K {fps_int}fps" if fps_int >= 45 else "4K"
            elif h >= 1440:
                lbl = f"1440p {fps_int}fps" if fps_int >= 45 else "1440p"
            elif h >= 1080:
                lbl = f"1080p {fps_int}fps" if fps_int >= 45 else "1080p"
            elif h >= 720:
                lbl = f"720p {fps_int}fps" if fps_int >= 45 else "720p"
            else:
                lbl = f"{h}p {fps_int}fps" if fps_int >= 45 else f"{h}p"

            print(f"QUALITY={lbl}|{h}|{best_cand.get('url')}")

    except Exception as e:
        print(f"ERROR={e}", file=sys.stderr)
        sys.exit(1)

if __name__ == "__main__":
    if len(sys.argv) < 2:
        print("Usage: vmp_yt_resolve.py <youtube_url>", file=sys.stderr)
        sys.exit(1)
    resolve_youtube(sys.argv[1])
