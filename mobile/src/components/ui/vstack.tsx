import { Children } from 'react';
import { View, type ViewProps } from 'react-native';
import { tv } from '@/components/ui/variants';

const vstack = tv({
  variants: {
    spacing: {
      0: '', 0.5: 'gap-0.5', 1: 'gap-1', 1.5: 'gap-1.5', 2: 'gap-2', 2.5: 'gap-2.5', 3: 'gap-3', 4: 'gap-4',
    },
  },
});

export type VStackProps = ViewProps & {
  className?: string;
  // In Tailwind steps, like gap-3.
  spacing?: 0 | 0.5 | 1 | 1.5 | 2 | 2.5 | 3 | 4;
};

// Stacks its children and sets the spacing between them. Without children it takes no space.
// Lists that can grow use List.
export function VStack({ children, className, spacing = 3, ...props }: VStackProps) {
  if (Children.toArray(children).length === 0) return null;
  return <View className={vstack({ className, spacing })} {...props}>{children}</View>;
}
