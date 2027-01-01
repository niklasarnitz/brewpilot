import {
  Host,
  TextInput,
  type TextInputProps,
  type TextInputRef,
} from "@expo/ui";
import { type Ref, useCallback, useRef } from "react";
import { Pressable, View } from "react-native";
import { Text } from "@/components/ui/text";
import { tv } from "@/components/ui/variants";
import { VStack } from "@/components/ui/vstack";
import { useColors } from "@/theme/colors";

const field = tv({ base: "min-h-12 justify-center rounded-xl bg-page px-3" });

type FieldProps = Readonly<
  TextInputProps & { className?: string; ref?: Ref<TextInputRef | null> }
>;

// The native input is only as tall as its text, so taps on the rest of the box would miss it.
// The box itself focuses the input, which makes the whole visible field tappable.
export function Field({
  ref,
  className,
  ...props
}: FieldProps) {
  const colors = useColors();
  const input = useRef<TextInputRef | null>(null);

  const attach = useCallback(
    (value: TextInputRef | null) => {
      input.current = value;
      if (typeof ref === "function") ref(value);
      else if (ref) ref.current = value;
    },
    [ref],
  );

  const focus = useCallback(() => input.current?.focus(), []);

  return (
    <Pressable
      accessible={false}
      className={field({ className })}
      disabled={props.editable === false}
      onPress={focus}
    >
      <Host matchContents={{ vertical: true }} style={{ width: "100%" }}>
        <TextInput
          ref={attach}
          placeholderTextColor={colors.placeholder}
          {...props}
        />
      </Host>
    </Pressable>
  );
}

// Text has its label above the field.
export function TextField({
  label,
  ...props
}: FieldProps & Readonly<{ label: string }>) {
  return (
    <VStack spacing={1}>
      <Text tone="muted" variant="detail">{label}</Text>
      <Field accessibilityLabel={label} {...props} />
    </VStack>
  );
}

// Numbers have their label on the left.
export function NumberField({
  label,
  decimal = false,
  ...props
}: FieldProps & Readonly<{ decimal?: boolean; label: string }>) {
  return (
    <View className="flex-row items-center gap-3">
      <Text className="flex-1">{label}</Text>
      <Field
        accessibilityLabel={label}
        className="w-32"
        keyboardType={decimal ? "decimal-pad" : "number-pad"}
        selectTextOnFocus
        textAlign="center"
        {...props}
      />
    </View>
  );
}
