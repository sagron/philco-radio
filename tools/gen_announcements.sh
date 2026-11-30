#!/bin/sh
# The "Classic robot" announcer clips (data/announce/classic/*.mp3), made offline with espeak-ng + the MBROLA
# us2 voice and a "vintage broadcast" filter: narrow band, compression, a little room echo.
# Replace any clip from the app (Sound → Announcements → Upload) with your own recording.
# Needs: espeak-ng, mbrola, mbrola-us2, ffmpeg.
set -e
cd "$(dirname "$0")/../data/announce/classic"
say() {  # id text
  espeak-ng -v mb-us2 -s 135 -p 38 -w /tmp/ann_$1.wav "$2"
  ffmpeg -loglevel error -y -i /tmp/ann_$1.wav -af \
    "adelay=150,highpass=f=280,lowpass=f=3400,acompressor=threshold=-18dB:ratio=4:attack=5:release=120,aecho=0.8:0.5:40:0.18,loudnorm=I=-16:TP=-1.5:LRA=7,apad=pad_dur=0.25" \
    -ac 1 -ar 22050 -b:a 48k "$1.mp3"
  rm -f /tmp/ann_$1.wav
}
say am "A. M. Radio"
say sw "Short Wave"
say fm "F. M. Radio"
say phono "Phonograph"
say bluetooth "Bluetooth"
say usb "Music from U. S. B."
say network "Music library"
say internet "Internet radio"
