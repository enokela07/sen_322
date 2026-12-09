from fastapi import FastAPI

app = FastAPI(title="School API")

@app.get("/")
def root():
    return "Hello World"


