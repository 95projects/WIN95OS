import { quadrat } from './w2mod.mjs';
postMessage('modul-worker: 7^2 = ' + quadrat(7) + ' meta=' + import.meta.url.split('/').pop());
