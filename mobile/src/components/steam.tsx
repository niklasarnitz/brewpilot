import {
  Canvas,
  Fill,
  ImageShader,
  Shader,
  Skia,
  useClock,
  useImage,
} from '@shopify/react-native-skia';
import { useCallback, useEffect } from 'react';
import { type LayoutChangeEvent, View } from 'react-native';
import { Easing, useDerivedValue, useSharedValue, withTiming } from 'react-native-reanimated';

// Bend the same moving plume into an arc. At a full turn, overlap the ends
// in texture space so the smoke can circulate without a visible seam.
const vapor = Skia.RuntimeEffect.Make(`
uniform shader smoke;
uniform float2 size;
uniform float time;
uniform float bend;
uniform float drop;

float strand(float x, float y, float straight) {
  float center = .5 - .60*y + .121*sin(10.8*y-.45);
  float u = mix(center,.5,straight) + x;
  float edge = 1.-smoothstep(.38,.5,abs(y));
  return smoke.eval(float2(u,y+.5)*1100.).r * edge;
}

half4 main(float2 xy) {
  float2 p = (xy-size*.5) / max(1.,min(size.x,size.y));
  float r = length(p);
  float impact = max(0.,drop-.24);
  float wave = r - .76*impact;
  float pulse = exp(-240.*wave*wave) * smoothstep(.21,.26,drop) * (1.-smoothstep(.64,1.,drop));
  p *= 1. + .16*pulse*cos(wave*53.);
  float k = max(.001,bend);
  // Ease the centre into place before the far side of the arc closes.
  float remaining = (1.-k)*(1.-k);
  float radius = .345 + .18*remaining/k;
  float2 q = p + float2(radius-.345*(1.-remaining),0.);
  float angle = atan(q.y,q.x);
  float dist = length(q)-radius;
  float y = angle*radius / mix(1.32,2.1677,k);
  float loop = smoothstep(.12,.92,k);
  float phase = mix(y*6.283185,angle,smoothstep(.2,.62,k));
  float t = time;
  float drift = .033*sin(phase*2.+t*1.1) + .013*sin(phase*4.-t*.8) + .005*cos(phase*7.+t*1.7);
  float x = dist + drift*mix(1.,.5,k);
  x *= mix(.88,2.05,loop);
  float v = y + .025*sin(phase+t*.92) - .019*cos(phase*3.-t*.6);
  float a = strand(x,v,1.-k);
  if (loop > 0.) {
    float u = fract(phase/6.283185+v-y-t*.095);
    float w = smoothstep(.14,.36,abs(u-.5));
    float ring = mix(strand(x,u-.5,0.),strand(x,fract(u+.5)-.5,0.),w);
    float ends = 1.-smoothstep(.32,.5,abs(y));
    a = mix(a,ring*mix(ends,1.,smoothstep(.45,.9,k))*1.48,loop);
  }
  float highlight = .5+.5*cos(phase*2.-time*1.72);
  a *= 1.12 + .56*highlight*highlight + 1.9*pulse;
  if (drop < 1.) {
    float fall = min(1.,drop/.24);
    float2 bead = float2(p.x,(p.y+.32*(1.-fall*fall))*.69);
    float d = length(bead);
    a += (.82*exp(-8000.*d*d)+.24*exp(-820.*d*d))*smoothstep(0.,.07,drop)*(1.-smoothstep(.23,.29,drop));
    float echo = wave+.064;
    a += pulse*(.07+.43*exp(-5000.*wave*wave)+.48*exp(-3500.*echo*echo));
  }
  float2 edge = abs(xy/size-.5);
  a *= 1.-smoothstep(.44,.5,max(edge.x,edge.y));
  return half4(half3(a),1.);
}`);

export function Steam({ active, found }: Readonly<{ active: boolean; found?: string }>) {
  const image = useImage(require('../../assets/steam.webp') as number);
  const clock = useClock();
  const size = useSharedValue({ width: 1, height: 1 });
  const bend = useSharedValue(0);
  const drop = useSharedValue(1);
  useEffect(() => {
    bend.set(withTiming(active ? 1 : 0, { duration: 1100, easing: Easing.inOut(Easing.sin) }));
  }, [active, bend]);
  useEffect(() => {
    if (!found) return;
    drop.set(0);
    drop.set(withTiming(1, { duration: 1200, easing: Easing.linear }));
  }, [found, drop]);
  const uniforms = useDerivedValue(() => ({
    size: [size.get().width, size.get().height],
    time: clock.get() / 1000,
    bend: bend.get(),
    drop: drop.get(),
  }));
  const measure = useCallback(({ nativeEvent: { layout: { width, height } } }: LayoutChangeEvent) => {
    size.set({ width, height });
  }, [size]);
  return (
    <View className="absolute inset-0" onLayout={measure} pointerEvents="none">
      <Canvas style={{ flex: 1 }}>
        {image && vapor && (
          <Fill>
            <Shader source={vapor} uniforms={uniforms}>
              <ImageShader image={image} tx="decal" ty="decal" />
            </Shader>
          </Fill>
        )}
      </Canvas>
    </View>
  );
}
