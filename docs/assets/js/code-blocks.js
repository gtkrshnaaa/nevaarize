/**
 * Nevaarize Documentation Code Blocks
 * Clipboard copy actions for wrapped documentation code blocks.
 */

(function() {
    'use strict';

    function fallbackCopy(text) {
        const area = document.createElement('textarea');
        area.value = text;
        area.setAttribute('readonly', '');
        area.style.position = 'fixed';
        area.style.top = '-9999px';
        area.style.opacity = '0';
        document.body.appendChild(area);
        area.select();
        let copied = false;
        try {
            copied = document.execCommand('copy');
        } catch (error) {
            copied = false;
        }
        area.remove();
        return copied;
    }

    async function copyText(text) {
        if (navigator.clipboard && window.isSecureContext) {
            try {
                await navigator.clipboard.writeText(text);
                return true;
            } catch (error) {
                // Fall through to the legacy copy path.
            }
        }
        return fallbackCopy(text);
    }

    function initCopyButtons() {
        document.querySelectorAll('[data-code-copy]').forEach(function(button) {
            if (button.dataset.copyReady === 'true') return;
            button.dataset.copyReady = 'true';
            let resetTimer;

            button.addEventListener('click', async function() {
                const block = button.closest('.code-block');
                const code = block ? block.querySelector('pre code') : null;
                const label = button.querySelector('.code-copy-label');
                if (!code || !label) return;

                const copied = await copyText(code.textContent);
                label.textContent = copied ? 'Copied' : 'Copy failed';
                button.classList.toggle('is-copied', copied);
                clearTimeout(resetTimer);
                resetTimer = setTimeout(function() {
                    label.textContent = 'Copy';
                    button.classList.remove('is-copied');
                }, 1600);
            });
        });
    }

    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', initCopyButtons);
    } else {
        initCopyButtons();
    }
})();
