import { View, type ViewProps } from 'react-native';
import { tv } from '@/components/ui/variants';

const card = tv({ base: 'rounded-3xl bg-card p-4' });

export function Card({ className, ...props }: ViewProps & { className?: string }) {
  return <View className={card({ className })} {...props} />;
}
