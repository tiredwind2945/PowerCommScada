import React, {useEffect, useRef} from 'react';
export function Icon({name, size = 18}) {
  return <img className={`eg-icon eg-icon-${name}`} src={`/assets/engineering-icons/${name}.svg`} width={size} height={size} alt="" aria-hidden="true"/>;
}
export function Badge({children, tone = 'neutral'}) {return <span className={`eg-badge eg-badge-${tone}`}>{children}</span>;}
export function Field({label, children, hint, error, className = ''}) {
  return <label className={`eg-field ${className}`}><span>{label}</span>{children}{hint && <small>{hint}</small>}{error && <small className="eg-inline-error">{error}</small>}</label>;
}
export function EmptyState({title, children}) {return <div className="eg-empty"><strong>{title}</strong>{children && <p>{children}</p>}</div>;}
export function Dialog({title, onClose, children, footer, wide = false}) {
  const ref = useRef(null);
  useEffect(() => {
    const dialog = ref.current;
    dialog.showModal();
    dialog.querySelector('input:not([readonly]):not([disabled]):not([type="hidden"]), select:not([disabled]), textarea:not([disabled])')?.focus();
    return () => {if (dialog.open) dialog.close();};
  }, []);
  return <dialog ref={ref} className={`eg-dialog ${wide ? 'eg-dialog-wide' : ''}`} aria-labelledby="eg-dialog-title" onCancel={event => {event.preventDefault(); onClose();}}>
    <div className="eg-dialog-header"><h2 id="eg-dialog-title">{title}</h2><button className="eg-icon-button" type="button" aria-label="关闭" onClick={onClose}><Icon name="close"/></button></div>
    <div className="eg-dialog-body">{children}</div>{footer && <div className="eg-dialog-footer">{footer}</div>}
  </dialog>;
}
