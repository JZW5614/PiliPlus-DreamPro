"""Build the farther and wider Dream Pro cinema over the accepted r58 APK."""
from build_r58 import build, parse_args


R58 = 'D4B900AEBE016C2912E52C6A97F5047F2A58ED80466F73AB9B9A2A7484E2C380'


if __name__ == '__main__':
    build(parse_args(), baseline_sha=R58, revision='r59')
