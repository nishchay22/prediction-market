import { useState, useEffect, useRef, useCallback } from 'react';

export function useWebSocket(url = 'ws://localhost:8081') {
  const [messages, setMessages] = useState([]);
  const [connected, setConnected] = useState(false);
  const [error, setError] = useState(null);
  const wsRef = useRef(null);
  const reconnectAttempts = useRef(0);
  const maxReconnectAttempts = 3;
  const pollingRef = useRef(null);
  const reconnectTimerRef = useRef(null);

  const addMessage = useCallback((msg) => {
    setMessages(prev => [msg, ...prev].slice(0, 50));
  }, []);

  const startPolling = useCallback(() => {
    if (pollingRef.current) return;
    pollingRef.current = setInterval(async () => {
      try {
        const res = await fetch('http://localhost:8080/api/ws-feed');
        if (res.ok) {
          const data = await res.json();
          if (Array.isArray(data)) {
            data.forEach(msg => addMessage(msg));
          }
        }
      } catch (e) {
        // silently fail polling
      }
    }, 2000);
  }, [addMessage]);

  const connect = useCallback(() => {
    try {
      const ws = new WebSocket(url);
      wsRef.current = ws;

      ws.onopen = () => {
        setConnected(true);
        setError(null);
        reconnectAttempts.current = 0;
        // Stop polling if it was running
        if (pollingRef.current) {
          clearInterval(pollingRef.current);
          pollingRef.current = null;
        }
      };

      ws.onmessage = (event) => {
        try {
          const data = JSON.parse(event.data);
          addMessage(data);
        } catch (e) {
          // ignore parse errors
        }
      };

      ws.onerror = () => {
        setError('WebSocket connection error');
      };

      ws.onclose = () => {
        setConnected(false);
        wsRef.current = null;
        
        if (reconnectAttempts.current < maxReconnectAttempts) {
          const delay = Math.min(1000 * Math.pow(2, reconnectAttempts.current), 8000);
          reconnectAttempts.current++;
          reconnectTimerRef.current = setTimeout(connect, delay);
        } else {
          setError('WebSocket failed, falling back to polling');
          startPolling();
        }
      };
    } catch (e) {
      setError('Failed to create WebSocket');
      startPolling();
    }
  }, [url, addMessage, startPolling]);

  useEffect(() => {
    connect();
    return () => {
      if (wsRef.current) wsRef.current.close();
      if (pollingRef.current) clearInterval(pollingRef.current);
      if (reconnectTimerRef.current) clearTimeout(reconnectTimerRef.current);
    };
  }, [connect]);

  return { messages, connected, error };
}
