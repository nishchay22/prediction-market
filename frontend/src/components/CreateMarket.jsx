import { useState, useEffect, useCallback } from 'react';

export default function CreateMarket({ isOpen, onClose, onCreateMarket }) {
  const [title, setTitle] = useState('');
  const [description, setDescription] = useState('');
  const [initialYesPrice, setInitialYesPrice] = useState(50);
  const [ipoDuration, setIpoDuration] = useState(300);

  // Close on Escape
  useEffect(() => {
    const handleEsc = (e) => {
      if (e.key === 'Escape') onClose();
    };
    if (isOpen) {
      window.addEventListener('keydown', handleEsc);
    }
    return () => window.removeEventListener('keydown', handleEsc);
  }, [isOpen, onClose]);

  const handleSubmit = useCallback((e) => {
    e.preventDefault();
    if (!title.trim()) return;
    onCreateMarket({
      title: title.trim(),
      description: description.trim(),
      creator_id: 1,
      initial_yes_price: initialYesPrice,
      ipo_duration_secs: parseInt(ipoDuration)
    });
    setTitle('');
    setDescription('');
    setInitialYesPrice(50);
    setIpoDuration(300);
    onClose();
  }, [title, description, initialYesPrice, ipoDuration, onCreateMarket, onClose]);

  if (!isOpen) return null;

  return (
    <div className="modal-overlay" onClick={onClose}>
      <div className="modal-content" onClick={(e) => e.stopPropagation()}>
        <header className="modal-header">
          <h2 className="modal-title">🚀 Launch New Market</h2>
          <button
            id="modal-close-btn"
            className="modal-close"
            onClick={onClose}
            aria-label="Close modal"
          >
            ×
          </button>
        </header>

        <form className="modal-body" onSubmit={handleSubmit}>
          <div className="input-group">
            <label className="input-label" htmlFor="create-title">Market Title</label>
            <input
              type="text"
              id="create-title"
              className="text-input"
              placeholder="e.g. Will AI pass the Turing test by 2027?"
              value={title}
              onChange={(e) => setTitle(e.target.value)}
              required
            />
          </div>

          <div className="input-group">
            <label className="input-label" htmlFor="create-description">Description</label>
            <textarea
              id="create-description"
              className="text-input textarea-input"
              placeholder="Describe the resolution criteria..."
              value={description}
              onChange={(e) => setDescription(e.target.value)}
            />
          </div>

          <div className="input-group">
            <label className="input-label" htmlFor="create-price-slider">
              Initial YES Price: {initialYesPrice}¢ ({initialYesPrice}% probability)
            </label>
            <div className="price-input-group">
              <input
                type="range"
                id="create-price-slider"
                className="price-slider"
                min="1"
                max="99"
                value={initialYesPrice}
                onChange={(e) => setInitialYesPrice(parseInt(e.target.value))}
              />
              <input
                type="number"
                className="price-number-input text-input"
                min="1"
                max="99"
                value={initialYesPrice}
                onChange={(e) => {
                  const val = Math.min(99, Math.max(1, parseInt(e.target.value) || 1));
                  setInitialYesPrice(val);
                }}
              />
            </div>
            <div className="probability-display">
              YES: {initialYesPrice}¢ • NO: {100 - initialYesPrice}¢
            </div>
          </div>

          <div className="input-group">
            <label className="input-label" htmlFor="create-duration">IPO Duration</label>
            <select
              id="create-duration"
              className="text-input select-input"
              value={ipoDuration}
              onChange={(e) => setIpoDuration(e.target.value)}
            >
              <option value="60">1 minute</option>
              <option value="300">5 minutes</option>
              <option value="900">15 minutes</option>
              <option value="3600">1 hour</option>
            </select>
          </div>

          {/* Live Preview */}
          <div className="market-preview">
            <div className="input-label" style={{ marginBottom: '8px' }}>Preview</div>
            <div className="market-preview-card glass-card">
              <div className="market-card-header">
                <h3 className="market-card-title">
                  {title || 'Your market title...'}
                </h3>
                <span className="market-badge ipo">
                  <span className="badge-dot"></span>
                  IPO
                </span>
              </div>
              <div className="price-display" style={{ marginTop: '8px' }}>
                <span className="price-tag">
                  <span className="price-label">YES</span>
                  <span className="price-yes">{initialYesPrice}¢</span>
                </span>
                <span className="price-tag">
                  <span className="price-label">NO</span>
                  <span className="price-no">{100 - initialYesPrice}¢</span>
                </span>
              </div>
            </div>
          </div>

          <button
            type="submit"
            id="create-submit-btn"
            className="btn-create"
            disabled={!title.trim()}
          >
            Launch IPO 🚀
          </button>
        </form>
      </div>
    </div>
  );
}
