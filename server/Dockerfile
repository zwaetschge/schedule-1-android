FROM python:3.12-slim

WORKDIR /app
COPY s1_relay_server.py /app/s1_relay_server.py

EXPOSE 27060/tcp
ENTRYPOINT ["python3", "/app/s1_relay_server.py", "--host", "0.0.0.0", "--port", "27060"]
