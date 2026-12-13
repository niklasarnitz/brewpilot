import { Image } from 'expo-image';
import { cssInterop } from 'nativewind';

// expo-image is not a React Native core view, so NativeWind needs to be told to map className.
cssInterop(Image, { className: 'style' });

declare module 'expo-image' {
  interface ImageProps {
    className?: string;
  }
}

export { Image };
