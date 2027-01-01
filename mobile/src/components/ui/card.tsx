import { tv } from '@/components/ui/variants';
import { VStack, type VStackProps } from '@/components/ui/vstack';

const card = tv({ base: 'rounded-3xl bg-card p-4' });

export function Card({ className, spacing = 0, ...props }: VStackProps) {
  return <VStack className={card({ className })} spacing={spacing} {...props} />;
}
