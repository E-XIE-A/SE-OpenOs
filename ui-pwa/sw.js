'use strict';
const CACHE_NAME = 'se-openos-alpha2.0-static-v1';
const ASSETS = [
  './',
  './index.html',
  './styles.css',
  './app.js',
  './manifest.webmanifest',
  './assets/icon-180.png',
  './assets/icon-192.png',
  './assets/icon-512.png',
  './assets/icon-maskable-512.png'
];
const STATIC_ASSET_URLS = new Set(ASSETS.map((asset) => new URL(asset, self.registration.scope).href));

self.addEventListener('install', (event) => {
  event.waitUntil(
    caches.open(CACHE_NAME)
      .then((cache) => cache.addAll(ASSETS))
      .then(() => self.skipWaiting())
  );
});

self.addEventListener('activate', (event) => {
  event.waitUntil(
    caches.keys()
      .then((keys) => Promise.all(
        keys.filter((key) => key !== CACHE_NAME).map((key) => caches.delete(key))
      ))
      .then(() => self.clients.claim())
  );
});

self.addEventListener('fetch', (event) => {
  const request = event.request;
  if (request.method !== 'GET') return;

  const url = new URL(request.url);
  // Only the fixed, same-origin app asset allowlist can touch Cache Storage.
  // All other requests, including hypothetical user-data/API routes, bypass this worker.
  if (url.origin !== self.location.origin || !STATIC_ASSET_URLS.has(url.href)) return;

  event.respondWith(
    caches.match(url.href).then((cached) => cached || fetch(request).catch(() => {
      return caches.match(new URL('./index.html', self.registration.scope).href);
    }))
  );
});
