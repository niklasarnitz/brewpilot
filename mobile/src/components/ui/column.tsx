import { Children, type PropsWithChildren } from 'react';
import { View } from 'react-native';
import { tv } from '@/components/ui/variants';

const column = tv({
  variants: { spacing: { none: '', small: 'gap-2', medium: 'gap-3', large: 'gap-4' } },
});

// Stacks the entries of a short list. Without entries it takes no space. Lists that can grow use List.
export function Column({ children, spacing = 'medium' }: PropsWithChildren<Readonly<{ spacing?: 'large' | 'medium' | 'none' | 'small' }>>) {
  if (Children.toArray(children).length === 0) return null;
  return <View className={column({ spacing })}>{children}</View>;
}
