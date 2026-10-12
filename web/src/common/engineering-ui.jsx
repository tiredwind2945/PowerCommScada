import React, {useEffect, useId, useRef} from 'react';
import devicesIcon from '../../workspaces/engineering/review-assets/devices.svg';
import pointsIcon from '../../workspaces/engineering/review-assets/points.svg';
import forwardIcon from '../../workspaces/engineering/review-assets/forward.svg';
import plusIcon from '../../workspaces/engineering/review-assets/plus.svg';
import searchIcon from '../../workspaces/engineering/review-assets/search.svg';
import chevronIcon from '../../workspaces/engineering/review-assets/chevron.svg';
import downIcon from '../../workspaces/engineering/review-assets/down.svg';
import gearIcon from '../../workspaces/engineering/review-assets/gear.svg';
import infoIcon from '../../workspaces/engineering/review-assets/info.svg';
import arrowIcon from '../../workspaces/engineering/review-assets/arrow.svg';
import backIcon from '../../workspaces/engineering/review-assets/back.svg';
import copyIcon from '../../workspaces/engineering/review-assets/copy.svg';
import trashIcon from '../../workspaces/engineering/review-assets/trash.svg';
import closeIcon from '../../workspaces/engineering/review-assets/close.svg';
import refreshIcon from '../../workspaces/engineering/review-assets/refresh.svg';
import checkIcon from '../../workspaces/engineering/review-assets/check.svg';
export const engineeringIcons = {devices: devicesIcon, points: pointsIcon, forward: forwardIcon, plus: plusIcon, search: searchIcon, chevron: chevronIcon, down: downIcon, gear: gearIcon, info: infoIcon, arrow: arrowIcon, back: backIcon, copy: copyIcon, trash: trashIcon, close: closeIcon, check: checkIcon, refresh: refreshIcon};
export function Icon({name, size = 18}) {
  return <img className={`eg-icon eg-icon-${name}`} src={engineeringIcons[name]} width={size} height={size} alt="" aria-hidden="true"/>;
}
export function Badge({children, tone = 'neutral'}) {return <span className={`eg-badge eg-badge-${tone}`}>{children}</span>;}
export function Field({label, children, hint, error, className = ''}) {
  return <label className={`eg-field ${className}`}><span>{label}</span>{children}{hint && <small>{hint}</small>}{error && <small className="eg-inline-error">{error}</small>}</label>;
}
export function EmptyState({title, children}) {return <div className="eg-empty"><strong>{title}</strong>{children && <p>{children}</p>}</div>;}
export function Dialog({title, onClose, children, footer, wide = false, busy = false}) {
  const ref = useRef(null);
  const titleId = useId();
  useEffect(() => {
    const dialog = ref.current;
    dialog.showModal();
    dialog.querySelector('input:not([readonly]):not([disabled]):not([type="hidden"]), select:not([disabled]), textarea:not([disabled])')?.focus();
    return () => {if (dialog.open) dialog.close();};
  }, []);
  return <dialog ref={ref} className={`eg-dialog ${wide ? 'eg-dialog-wide' : ''}`} aria-labelledby={titleId} onCancel={event => {event.preventDefault(); if (!busy) onClose();}}>
    <div className="eg-dialog-header"><h2 id={titleId}>{title}</h2><button className="eg-icon-button" type="button" aria-label="关闭" disabled={busy} onClick={onClose}><Icon name="close"/></button></div>
    <div className="eg-dialog-body">{children}</div>{footer && <div className="eg-dialog-footer">{footer}</div>}
  </dialog>;
}
