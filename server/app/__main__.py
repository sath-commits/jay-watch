"""`python -m app`: run the server on $PORT."""

import os

import uvicorn

if __name__ == "__main__":
    uvicorn.run("app.main:create_app", factory=True, host="0.0.0.0", port=int(os.environ.get("PORT", "8000")),
                access_log=False, workers=1)
