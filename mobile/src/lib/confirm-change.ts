import { Alert } from 'react-native';

export function confirmChange(title: string, message: string, label: string, run: () => void,
  { cancel = 'Cancel', destructive = true } = {}) {
  Alert.alert(title, message, [
    { text: cancel, style: 'cancel' },
    { text: label, style: destructive ? 'destructive' : undefined, onPress: run },
  ]);
}
