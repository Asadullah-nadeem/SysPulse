// SPDX-License-Identifier: MIT
// Unified Reusable Button Component (<sp-button> & AppButton.html)

window.AppButton = (function () {
  const VARIANT_CLASSES = {
    primary: 'sp-btn sp-btn-primary',
    success: 'sp-btn sp-btn-success',
    danger: 'sp-btn sp-btn-danger',
    warning: 'sp-btn sp-btn-warning',
    neutral: 'sp-btn sp-btn-neutral',
    'outline-danger': 'sp-btn sp-btn-outline-danger',
    'outline-success': 'sp-btn sp-btn-outline-success'
  };

  function html({ label, variant = 'neutral', size = 'sm', icon = '', onClick = '', id = '', type = 'button', extraClass = '' }) {
    const cls = `${VARIANT_CLASSES[variant] || VARIANT_CLASSES.neutral} sp-btn-${size} ${extraClass}`.trim();
    const iconSvg = icon ? window.AppIcon.svg(icon, size === 'sm' ? 14 : 16) : '';
    const idAttr = id ? `id="${id}"` : '';
    const clickAttr = onClick ? `onclick="${onClick}"` : '';
    return `<button type="${type}" ${idAttr} class="${cls}" ${clickAttr}>${iconSvg}<span>${label}</span></button>`;
  }

  class SpButtonElement extends HTMLElement {
    connectedCallback() {
      const variant = this.getAttribute('variant') || 'neutral';
      const size = this.getAttribute('size') || 'md';
      const icon = this.getAttribute('icon') || '';
      const label = this.getAttribute('label') || this.textContent.trim();
      const btnType = this.getAttribute('type') || 'button';

      this.className = `${VARIANT_CLASSES[variant] || VARIANT_CLASSES.neutral} sp-btn-${size}`;
      this.setAttribute('role', 'button');
      if (btnType === 'submit') this.dataset.submit = 'true';
      const iconSvg = icon ? window.AppIcon.svg(icon, size === 'sm' ? 14 : 16) : '';
      this.innerHTML = `${iconSvg}<span>${label}</span>`;
    }
  }

  if (!customElements.get('sp-button')) {
    customElements.define('sp-button', SpButtonElement);
  }

  return { html };
})();
