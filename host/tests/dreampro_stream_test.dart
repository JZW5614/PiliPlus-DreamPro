import 'package:PiliPlus/utils/dreampro_cinema.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  const port4483 = 'https://edge.example:4483/v/audio.m4s?token=a%2BB';
  const standard = 'https://origin.example/v/audio.m4s?token=c%2Fd%3D';
  const mcdn = 'https://edge.example:443/v/audio.m4s?os=mcdn';

  test('chooses a standard HTTPS backup with its original query intact', () {
    expect(dreamProHttpsStream([port4483, mcdn, standard]), standard);
  });

  test('accepts a standard-port edge when no other standard URL exists', () {
    expect(dreamProHttpsStream([port4483, mcdn]), mcdn);
  });

  test(
    'leaves nonstandard-only and empty lists to the existing CDN policy',
    () {
      expect(dreamProHttpsStream([port4483, 'http://edge.example/v']), isNull);
      expect(dreamProHttpsStream([]), isNull);
    },
  );
}
