import React, {useId, useRef, useState} from 'react';
import {ipInputAllowed, ipValid} from '../validation/host.mjs';
import './ip-address-input.css';

export function IpAddressInput({value = '', onChange, showEmptyError = true, ...props}) {
  const errorId = useId();
  const composing = useRef(false);
  const [composition, setComposition] = useState(null);
  const [error, setError] = useState('');
  const [focused, setFocused] = useState(false);
  const formatError = !focused && value && !ipValid(value) ? '请填写有效的 IPv4 或 IPv6 地址。' : '';
  const message = error || formatError;
  function accept(input) {
    if (!ipInputAllowed(input.value)) {
      input.value = value;
      setError('仅支持 IP 地址，不能输入中文、空格或其他无关字符。');
      return;
    }
    setError('');
    onChange(input.value);
  }
  return <span className="pc-ip-field">
    <input {...props} type="text" value={composition ?? value} maxLength={128}
      autoComplete="off" spellCheck={false} autoCapitalize="none"
      aria-invalid={!!message} aria-describedby={message ? errorId : undefined}
      onFocus={() => setFocused(true)}
      onBlur={() => {setFocused(false);if (!value) setError(showEmptyError ? '请填写装置 IP 地址。' : '');}}
      onCompositionStart={() => {composing.current = true;setComposition(value);}}
      onCompositionEnd={event => {composing.current = false;setComposition(null);accept(event.currentTarget);}}
      onChange={event => {if (composing.current) setComposition(event.target.value);else accept(event.currentTarget);}}/>
    {message && <small id={errorId} className="pc-ip-error" role="alert">{message}</small>}
  </span>;
}
