enum CinemaProjection {
  vr180('VR180'),
  vr360('VR360'),
  fisheye180('VR180 鱼眼');

  const CinemaProjection(this.label);
  final String label;
}

enum CinemaStereo {
  mono('单眼'),
  sbs('左右眼'),
  overUnder('上下眼'),
  reversedSbs('右左眼');

  const CinemaStereo(this.label);
  final String label;
}

typedef CinemaVideoFormat = (CinemaProjection, CinemaStereo);

final _vr180 = RegExp(r'vr[ _-]*180|180\s*(?:°|度|分频|vr)|半全景');
final _vr360 = RegExp(r'vr[ _-]*360|360\s*(?:°|度|分频|vr)|全景');
final _fisheye = RegExp(r'\bfish[ -]?eye\b|鱼眼');
final _overUnder = RegExp(
  r'\b(?:ou|hou|fou|tb|htb|ftb)\b|上下(?:眼|分屏|分频|格式|3d)|[半全]高(?!清)',
);
final _reversedSbs = RegExp(r'\b(?:rl|right-left)\b|右左眼');
final _sbs = RegExp(
  r'\b(?:sbs|hsbs|fsbs|lr|left-right)\b|左右(?:眼|分屏|分频|格式|3d)|[半全]宽',
);
final _stereoscopic = RegExp(r'\b3d\b|双眼|立体|180\s*分频');
final _mono = RegExp(r'\bmono\b|单目|单眼');

CinemaVideoFormat cinemaVideoFormat(String metadata, {String part = ''}) {
  final text = metadata.toLowerCase();
  CinemaProjection? projectionHint(String value) => switch (value) {
    _ when _fisheye.hasMatch(value) => CinemaProjection.fisheye180,
    _ when _vr180.hasMatch(value) => CinemaProjection.vr180,
    _ when _vr360.hasMatch(value) => CinemaProjection.vr360,
    _ => null,
  };
  // A part can override the title when a multi-part upload has different formats.
  final partText = part.toLowerCase();
  final projection =
      projectionHint(partText) ??
      projectionHint(text) ??
      CinemaProjection.vr180;
  CinemaStereo? stereoHint(String value) => switch (value) {
    _ when _overUnder.hasMatch(value) => CinemaStereo.overUnder,
    _ when _reversedSbs.hasMatch(value) => CinemaStereo.reversedSbs,
    _ when _sbs.hasMatch(value) => CinemaStereo.sbs,
    _ when _mono.hasMatch(value) => CinemaStereo.mono,
    _ => null,
  };
  final stereo =
      stereoHint(partText) ??
      stereoHint(text) ??
      (_stereoscopic.hasMatch('$partText $text') ||
              projection != CinemaProjection.vr360
          ? CinemaStereo.sbs
          : CinemaStereo.mono);
  return (projection, stereo);
}
